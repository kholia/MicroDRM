#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

class DreamCdcControl {
public:
    struct Snapshot {
        bool connected = false;
        std::string path;
        std::string lastLine;
        uint32_t requestedFrequency = 789000;
        uint64_t commandsSent = 0;
        uint64_t acknowledgements = 0;
        uint64_t reconnects = 0;
        uint64_t errors = 0;
    };

    DreamCdcControl(std::string preferredPath = {},
                    std::string discoveryPattern = {});
    ~DreamCdcControl();

    DreamCdcControl(const DreamCdcControl&) = delete;
    DreamCdcControl& operator=(const DreamCdcControl&) = delete;

    void start();
    void stop();
    bool requestFrequency(uint32_t frequencyHz);
    void reconnect();
    Snapshot snapshot() const;

private:
    void worker();
    int openDevice(std::string& openedPath) const;
    bool writeFrequency(int fd, uint32_t frequencyHz);
    void consume(const char* data, size_t length);
    void consumeLine(const std::string& line);
    void setConnection(bool connected, const std::string& path);

    const std::string preferredPath_;
    const std::string discoveryPattern_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> reconnectRequested_{false};
    std::atomic<uint32_t> requestedFrequency_{789000};
    std::atomic<uint64_t> requestGeneration_{1};
    std::thread worker_;
    mutable std::mutex stateMutex_;
    std::condition_variable wake_;
    std::mutex wakeMutex_;
    Snapshot state_;
    std::string receiveBuffer_;
};
