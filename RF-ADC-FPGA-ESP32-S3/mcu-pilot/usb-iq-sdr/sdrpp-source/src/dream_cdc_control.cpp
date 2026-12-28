#include "dream_cdc_control.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <glob.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

namespace {
constexpr uint32_t kMinimumFrequency = 1000;
constexpr uint32_t kMaximumFrequency = 14999000;

std::vector<std::string> globPaths(const std::string& pattern) {
    std::vector<std::string> paths;
    if (pattern.empty()) return paths;
    glob_t matches{};
    if (glob(pattern.c_str(), 0, nullptr, &matches) == 0) {
        for (size_t i = 0; i < matches.gl_pathc; ++i) {
            paths.emplace_back(matches.gl_pathv[i]);
        }
    }
    globfree(&matches);
    std::sort(paths.begin(), paths.end());
    return paths;
}

bool writeAll(int fd, const char* data, size_t length) {
    size_t offset = 0;
    while (offset != length) {
        const ssize_t written = write(fd, data + offset, length - offset);
        if (written > 0) {
            offset += static_cast<size_t>(written);
            continue;
        }
        if (written < 0 && errno == EINTR) continue;
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            fd_set writable;
            FD_ZERO(&writable);
            FD_SET(fd, &writable);
            timeval timeout{0, 100000};
            if (select(fd + 1, nullptr, &writable, nullptr, &timeout) >= 0)
                continue;
        }
        return false;
    }
    return true;
}
}  // namespace

DreamCdcControl::DreamCdcControl(std::string preferredPath,
                                 std::string discoveryPattern)
    : preferredPath_(std::move(preferredPath)),
      discoveryPattern_(discoveryPattern.empty()
#if defined(__APPLE__)
                            ? "/dev/cu.usbmodemDREAMIQCDC*"
#else
                            ? "/dev/ttyACM*"
#endif
                            : std::move(discoveryPattern)) {
    state_.requestedFrequency = requestedFrequency_.load();
}

DreamCdcControl::~DreamCdcControl() { stop(); }

void DreamCdcControl::start() {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true)) return;
    stopRequested_.store(false);
    worker_ = std::thread(&DreamCdcControl::worker, this);
}

void DreamCdcControl::stop() {
    if (!running_.exchange(false)) return;
    stopRequested_.store(true);
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

bool DreamCdcControl::requestFrequency(uint32_t frequencyHz) {
    if (frequencyHz < kMinimumFrequency || frequencyHz > kMaximumFrequency)
        return false;
    requestedFrequency_.store(frequencyHz);
    requestGeneration_.fetch_add(1);
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state_.requestedFrequency = frequencyHz;
    }
    wake_.notify_all();
    return true;
}

void DreamCdcControl::reconnect() {
    reconnectRequested_.store(true);
    wake_.notify_all();
}

DreamCdcControl::Snapshot DreamCdcControl::snapshot() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return state_;
}

int DreamCdcControl::openDevice(std::string& openedPath) const {
    std::vector<std::string> candidates;
    if (!preferredPath_.empty()) candidates.push_back(preferredPath_);
    const auto discovered = globPaths(discoveryPattern_);
    for (const auto& path : discovered) {
        if (std::find(candidates.begin(), candidates.end(), path) ==
            candidates.end()) {
            candidates.push_back(path);
        }
    }

    for (const auto& path : candidates) {
        const int fd = open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd < 0) continue;
        termios attributes{};
        if (tcgetattr(fd, &attributes) != 0) {
            close(fd);
            continue;
        }
        cfmakeraw(&attributes);
        cfsetispeed(&attributes, B115200);
        cfsetospeed(&attributes, B115200);
        attributes.c_cflag |= CLOCAL | CREAD;
        if (tcsetattr(fd, TCSANOW, &attributes) != 0) {
            close(fd);
            continue;
        }
        tcflush(fd, TCIOFLUSH);
        openedPath = path;
        return fd;
    }
    return -1;
}

bool DreamCdcControl::writeFrequency(int fd, uint32_t frequencyHz) {
    const std::string command = "FREQ " + std::to_string(frequencyHz) + "\n";
    return writeAll(fd, command.data(), command.size());
}

void DreamCdcControl::consume(const char* data, size_t length) {
    receiveBuffer_.append(data, length);
    for (;;) {
        const size_t newline = receiveBuffer_.find('\n');
        if (newline == std::string::npos) break;
        std::string line = receiveBuffer_.substr(0, newline);
        receiveBuffer_.erase(0, newline + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        consumeLine(line);
    }
    if (receiveBuffer_.size() > 16384) receiveBuffer_.clear();
}

void DreamCdcControl::consumeLine(const std::string& line) {
    if (line.empty()) return;
    std::lock_guard<std::mutex> lock(stateMutex_);
    state_.lastLine = line;
    if (line.rfind("OK FREQ=", 0) == 0) ++state_.acknowledgements;
    if (line.rfind("ERR ", 0) == 0) ++state_.errors;
}

void DreamCdcControl::setConnection(bool connected, const std::string& path) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    state_.connected = connected;
    state_.path = connected ? path : std::string{};
}

void DreamCdcControl::worker() {
    int fd = -1;
    uint64_t sentGeneration = 0;
    std::string openedPath;

    while (!stopRequested_.load()) {
        if (reconnectRequested_.exchange(false) && fd >= 0) {
            close(fd);
            fd = -1;
            sentGeneration = 0;
            setConnection(false, {});
        }

        if (fd < 0) {
            openedPath.clear();
            fd = openDevice(openedPath);
            if (fd < 0) {
                std::unique_lock<std::mutex> lock(wakeMutex_);
                wake_.wait_for(lock, std::chrono::milliseconds(500));
                continue;
            }
            receiveBuffer_.clear();
            sentGeneration = 0;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                state_.connected = true;
                state_.path = openedPath;
                ++state_.reconnects;
            }
        }

        const uint64_t generation = requestGeneration_.load();
        if (generation != sentGeneration) {
            if (!writeFrequency(fd, requestedFrequency_.load())) {
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    ++state_.errors;
                }
                close(fd);
                fd = -1;
                setConnection(false, {});
                continue;
            }
            sentGeneration = generation;
            std::lock_guard<std::mutex> lock(stateMutex_);
            ++state_.commandsSent;
        }

        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(fd, &readable);
        timeval timeout{0, 100000};
        const int selected = select(fd + 1, &readable, nullptr, nullptr,
                                    &timeout);
        if (selected < 0 && errno != EINTR) {
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                ++state_.errors;
            }
            close(fd);
            fd = -1;
            setConnection(false, {});
            continue;
        }
        if (selected > 0 && FD_ISSET(fd, &readable)) {
            char buffer[4096];
            const ssize_t received = read(fd, buffer, sizeof(buffer));
            if (received > 0) {
                consume(buffer, static_cast<size_t>(received));
            } else if (received == 0 ||
                       (errno != EAGAIN && errno != EWOULDBLOCK &&
                        errno != EINTR)) {
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    ++state_.errors;
                }
                close(fd);
                fd = -1;
                setConnection(false, {});
            }
        }
    }

    if (fd >= 0) close(fd);
    setConnection(false, {});
}
