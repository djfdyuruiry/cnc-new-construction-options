#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "common/serialport.h"

#if !defined(_WIN32)
#include <chrono>
#include <fcntl.h>
#include <sys/select.h>
#include <thread>
#include <unistd.h>
#endif

#if defined(_WIN32) || defined(__APPLE__)
int main()
{
    // No virtual serial pair available on Windows/macos for now; the
    // wrapper is exercised by the Linux/macOS PTY test and by the game.
    printf("serialport test skipped on Windows/macOS\n");
    return 0;
}
#else

namespace
{

bool wait_for_read(SerialPortClass& port, unsigned char* dest, int len, int timeout_ms)
{
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        int got = port.Read(dest, len);
        if (got > 0) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

} // namespace

int main()
{
    int ret = 0;

    // Opening a device that does not exist must fail cleanly.
    {
        SerialPortClass port;
        if (port.Open("/dev/nco-no-such-serial-port", 19200, SerialParity::None, 8, 1, SerialFlowControl::None)) {
            fprintf(stderr, "Open() on a missing device unexpectedly succeeded\n");
            ret = 1;
        }
    }

    int host_fd = posix_openpt(O_RDWR | O_NOCTTY);
    if (host_fd < 0) {
        fprintf(stderr, "posix_openpt() failed\n");
        return 1;
    }
    if (grantpt(host_fd) != 0 || unlockpt(host_fd) != 0) {
        fprintf(stderr, "grantpt()/unlockpt() failed\n");
        return 1;
    }
    char* client_name_c = ptsname(host_fd);
    if (client_name_c == nullptr) {
        fprintf(stderr, "ptsname() failed\n");
        return 1;
    }
    std::string client_name = client_name_c;

    SerialPortClass client;
    if (!client.Open(client_name.c_str(), 19200, SerialParity::None, 8, 1, SerialFlowControl::None)) {
        fprintf(stderr, "Open(%s) failed\n", client_name.c_str());
        ret = 1;
    } else if (!client.IsOpen()) {
        fprintf(stderr, "IsOpen() false after successful Open()\n");
        ret = 1;
    }

    // Host -> client through SerialPortClass::Read().
    {
        const char* message = "hello-serial";
        if (write(host_fd, message, strlen(message)) != (ssize_t)strlen(message)) {
            fprintf(stderr, "write() to PTY host failed\n");
            ret = 1;
        }
        char buffer[64] = {0};
        if (!wait_for_read(client, reinterpret_cast<unsigned char*>(buffer), sizeof(buffer), 2000)) {
            fprintf(stderr, "timed out waiting for data from PTY host\n");
            ret = 1;
        } else if (strncmp(buffer, message, strlen(message)) != 0) {
            fprintf(stderr, "Read() returned '%s', expected '%s'\n", buffer, message);
            ret = 1;
        }
    }

    // SerialPortClass::Write() -> host.
    {
        const char* message = "reply-serial";
        if (client.Write(reinterpret_cast<const unsigned char*>(message), strlen(message)) <= 0) {
            fprintf(stderr, "Write() failed\n");
            ret = 1;
        }
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(host_fd, &readfds);
        timeval timeout{2, 0};
        if (select(host_fd + 1, &readfds, nullptr, nullptr, &timeout) <= 0) {
            fprintf(stderr, "timed out waiting for data on PTY host\n");
            ret = 1;
        } else {
            char buffer[64] = {0};
            int got = read(host_fd, buffer, sizeof(buffer) - 1);
            if (got <= 0 || strncmp(buffer, message, strlen(message)) != 0) {
                fprintf(stderr, "host read '%.*s', expected '%s'\n", got, buffer, message);
                ret = 1;
            }
        }
    }

    // Enumeration should list the PTY client.
    {
        bool found = false;
        for (const auto& info : SerialPortClass::Enumerate()) {
            if (info.name == client_name) {
                found = true;
                break;
            }
        }
        if (!found) {
            fprintf(stderr, "Enumerate() did not list %s\n", client_name.c_str());
            ret = 1;
        }
    }

    client.Close();
    if (client.IsOpen()) {
        fprintf(stderr, "IsOpen() true after Close()\n");
        ret = 1;
    }
    close(host_fd);

    return ret;
}

#endif
