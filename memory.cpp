#include "smemory.h"
#include "driver/driver_syscall.h"
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <cstring>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

using namespace pointer;

bool init(const std::string &package);

static std::vector<std::string> split_str(const std::string &s, char delimiter) {
    std::vector<std::string> tokens;
    std::string token;
    std::istringstream tokenStream(s);
    while (std::getline(tokenStream, token, delimiter)) {
        tokens.push_back(token);
    }
    return tokens;
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        std::cout << "用法: ./memory <目标包名> [端口号，默认8899]" << std::endl;
        return 0;
    }

    std::string target_pkg = argv[1];
    int port = (argc >= 3) ? std::stoi(argv[2]) : 8899;

    if (!init(target_pkg)) {
        std::cerr << "初始化驱动或未找到目标进程: " << target_pkg << std::endl;
        return -1;
    }

    int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) {
        std::cerr << "创建 Socket 失败" << std::endl;
        return -1;
    }

    sockaddr_in servaddr{}, cliaddr{};
    servaddr.sin_family = AF_INET;
    servaddr.sin_addr.s_addr = inet_addr("127.0.0.1");
    servaddr.sin_port = htons(port);

    if (bind(sockfd, (const struct sockaddr *)&servaddr, sizeof(servaddr)) < 0) {
        std::cerr << "端口绑定失败: " << port << std::endl;
        close(sockfd);
        return -1;
    }

    std::cout << "UDP 内存服务已启动 -> 127.0.0.1:" << port << std::endl;

    char buffer[2048];
    socklen_t len = sizeof(cliaddr);

    while (true) {
        int n = recvfrom(sockfd, buffer, sizeof(buffer) - 1, 0, (struct sockaddr *)&cliaddr, &len);
        if (n <= 0) continue;
        buffer[n] = '\0';

        std::string cmd(buffer);
        std::string reply = "ERR";

        try {
            auto parts = split_str(cmd, ':');
            if (!parts.empty()) {
                // 1. 获取模块基址: "base:libil2cpp.so" 或 "base:libUnreal.so:Cd"
                if (parts[0] == "base" && parts.size() >= 2) {
                    const char *seg = (parts.size() >= 3) ? parts[2].c_str() : "Xa";
                    uintptr_t mod_base = smemory::get_module_base_str(parts[1].c_str(), 1, seg);
                    reply = std::to_string(mod_base);
                }
                // 2. 直接地址读取: "read:int:十进制地址"
                else if (parts[0] == "read" && parts.size() >= 3) {
                    uintptr_t addr = std::stoull(parts[2]);
                    if (parts[1] == "int") reply = std::to_string(read_int(addr));
                    else if (parts[1] == "float") reply = std::to_string(read_float(addr));
                    else if (parts[1] == "double") reply = std::to_string(read_double(addr));
                    else if (parts[1] == "qword") reply = std::to_string(read_qword(addr));
                }
                // 3. 指针链读取: "chain:int:libil2cpp.so:0x10,0x20,0x30" (默认Xa段，支持第5段传Cd/Cb)
                else if (parts[0] == "chain" && parts.size() >= 4) {
                    const char *seg = (parts.size() >= 5) ? parts[4].c_str() : "Xa";
                    uintptr_t base = smemory::get_module_base_str(parts[2].c_str(), 1, seg);
                    if (base != 0) {
                        auto offset_strs = split_str(parts[3], ',');
                        std::vector<uintptr_t> offsets;
                        for (const auto &os : offset_strs) {
                            if (!os.empty()) offsets.push_back(std::stoull(os, nullptr, 16));
                        }
                        uintptr_t final_addr = pointer::get_pointer64(base, offsets);
                        if (final_addr != 0) {
                            if (parts[1] == "int") reply = std::to_string(read_int(final_addr));
                            else if (parts[1] == "float") reply = std::to_string(read_float(final_addr));
                            else if (parts[1] == "double") reply = std::to_string(read_double(final_addr));
                            else if (parts[1] == "qword") reply = std::to_string(read_qword(final_addr));
                        }
                    }
                }
                // 4. 直接地址写入: "write:int:十进制地址:数值"
                else if (parts[0] == "write" && parts.size() >= 4) {
                    uintptr_t addr = std::stoull(parts[2]);
                    if (parts[1] == "int") { write_int(addr, std::stoi(parts[3])); reply = "OK"; }
                    else if (parts[1] == "float") { write_float(addr, std::stof(parts[3])); reply = "OK"; }
                    else if (parts[1] == "double") { write_double(addr, std::stod(parts[3])); reply = "OK"; }
                    else if (parts[1] == "qword") { write_qword(addr, std::stoull(parts[3])); reply = "OK"; }
                }
                // 5. 退出服务: "exit"
                else if (parts[0] == "exit") {
                    sendto(sockfd, "BYE", 3, 0, (const struct sockaddr *)&cliaddr, len);
                    break;
                }
            }
        } catch (...) {
            reply = "ERR_EXCEPTION";
        }

        sendto(sockfd, reply.c_str(), reply.size(), 0, (const struct sockaddr *)&cliaddr, len);
    }

    close(sockfd);
    return 0;
}

bool init(const std::string &package) {
    auto pid = smemory::get_package_pid(package);
    static auto driver_mgr = new syscall_driver();

    auto read_flag = smemory::set_read<uintptr_t>([&](uintptr_t address, void *data, size_t size) -> long {
        return driver_mgr->read(address, data, size);
    });

    auto write_flag = smemory::set_write<uintptr_t>([&](uintptr_t address, void *data, size_t size) -> long {
        return driver_mgr->write(address, data, size);
    });

    if (!read_flag || !write_flag) {
        std::cout << "设置自定义读写失败" << std::endl;
        return false;
    }

    if (pid <= 0)
        return false;
    std::cout << "进程PID: " << pid << std::endl;
    driver_mgr->set_pid(pid);
    return true;
}

