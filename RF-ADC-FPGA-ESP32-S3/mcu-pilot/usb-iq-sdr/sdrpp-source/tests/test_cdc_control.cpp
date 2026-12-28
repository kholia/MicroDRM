#include "dream_cdc_control.h"

#include <fcntl.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif
#include <sys/select.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace {
bool waitForCommand(int fd, std::string& received) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(fd, &readable);
        timeval timeout{0, 100000};
        if (select(fd + 1, &readable, nullptr, nullptr, &timeout) > 0) {
            char buffer[128];
            const ssize_t count = read(fd, buffer, sizeof(buffer));
            if (count > 0) {
                received.append(buffer, static_cast<size_t>(count));
                if (received.find('\n') != std::string::npos) return true;
            }
        }
    }
    return false;
}
}  // namespace

int main() {
    int master = -1;
    int slave = -1;
    char slaveName[256]{};
    if (openpty(&master, &slave, slaveName, nullptr, nullptr) != 0) {
        std::perror("openpty");
        return EXIT_FAILURE;
    }
    close(slave);

    DreamCdcControl control(slaveName, "/definitely/not/a/device/*");
    if (!control.requestFrequency(778000)) return EXIT_FAILURE;
    if (control.requestFrequency(999)) return EXIT_FAILURE;
    control.start();

    std::string command;
    if (!waitForCommand(master, command) || command != "FREQ 778000\n") {
        std::fprintf(stderr, "unexpected command: %s\n", command.c_str());
        control.stop();
        close(master);
        return EXIT_FAILURE;
    }

    const char response[] = "OK FREQ=778000 PHASE=111383486 SEQ=1\r\n";
    if (write(master, response, sizeof(response) - 1) !=
        static_cast<ssize_t>(sizeof(response) - 1)) {
        control.stop();
        close(master);
        return EXIT_FAILURE;
    }

    DreamCdcControl::Snapshot state;
    for (int attempt = 0; attempt < 30; ++attempt) {
        state = control.snapshot();
        if (state.acknowledgements == 1) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    control.stop();
    close(master);

    const bool passed = state.commandsSent == 1 &&
                        state.acknowledgements == 1 &&
                        state.requestedFrequency == 778000 &&
                        state.lastLine.find("OK FREQ=778000") == 0;
    std::printf("dream-cdc-control path=%s sent=%llu ack=%llu verdict=%s\n",
                slaveName,
                static_cast<unsigned long long>(state.commandsSent),
                static_cast<unsigned long long>(state.acknowledgements),
                passed ? "PASS" : "FAIL");
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
