#include "http.h"
#include "smemory.h"
#include "smmap.h"
#include "sutils.h"
#include "easy_verfy.h"
#include "driver/driver_syscall.h"
#include "verify.h"
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <cstring>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include "json.hpp"

// 按分隔符切分字符串
static std::vector<std::string> split_str(const std::string &s, char delimiter) {
    std::vector<std::string> tokens;
    std::string token;
    std::istringstream tokenStream(s);
    while (std::getline(tokenStream, token, delimiter)) {
        tokens.push_back(token);
    }
    return tokens;
}

// UDP 守护服务模式（供懒人精灵高频调用）
static int run_udp_service(const std::string &target_pkg, int port) {
    static auto driver_mgr = new syscall_driver();
    bool read_flag = smemory::set_read<uintptr_t>([&](uintptr_t address, void *data, size_t size) -> long {
        return driver_mgr->read(address, data, size);
    });
    bool write_flag = smemory::set_write<uintptr_t>([&](uintptr_t address, void *data, size_t size) -> long {
        return driver_mgr->write(address, data, size);
    });

    if (!read_flag || !write_flag) {
        std::cerr << "驱动读写设置失败!" << std::endl;
        return -1;
    }

    auto pid = smemory::get_package_pid(target_pkg.c_str());
    if (pid <= 0) {
        std::cerr << "未找到目标进程: " << target_pkg << std::endl;
        return -1;
    }
    driver_mgr->set_pid(pid);

    int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) return -1;

    sockaddr_in servaddr{}, cliaddr{};
    servaddr.sin_family = AF_INET;
    servaddr.sin_addr.s_addr = inet_addr("127.0.0.1");
    servaddr.sin_port = htons(port);

    if (bind(sockfd, (const struct sockaddr *)&servaddr, sizeof(servaddr)) < 0) {
        close(sockfd);
        return -1;
    }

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
                // 1. 获取模块基址: "base:libil2cpp.so"
                if (parts[0] == "base" && parts.size() >= 2) {
                    const char *seg = (parts.size() >= 3) ? parts[2].c_str() : "Xa";
                    uintptr_t mod_base = smemory::get_module_base_str(parts[1].c_str(), 1, seg);
                    reply = std::to_string(mod_base);
                }
                // 2. 直接地址读取: "read:int:十进制地址"
                else if (parts[0] == "read" && parts.size() >= 3) {
                    uintptr_t addr = std::stoull(parts[2]);
                    if (parts[1] == "int") reply = std::to_string(pointer::read_int(addr));
                    else if (parts[1] == "float") reply = std::to_string(pointer::read_float(addr));
                    else if (parts[1] == "double") reply = std::to_string(pointer::read_double(addr));
                    else if (parts[1] == "qword") reply = std::to_string(pointer::read_qword(addr));
                }
                // 3. 指针链读取: "chain:int:libil2cpp.so:0x10,0x20,0x30"
                else if (parts[0] == "chain" && parts.size() >= 4) {
                    uintptr_t base = smemory::get_module_base_str(parts[2].c_str(), 1, "Xa");
                    if (base != 0) {
                        auto offset_strs = split_str(parts[3], ',');
                        std::vector<uintptr_t> offsets;
                        for (const auto &os : offset_strs) {
                            if (!os.empty()) offsets.push_back(std::stoull(os, nullptr, 16));
                        }
                        uintptr_t final_addr = pointer::get_pointer64(base, offsets);
                        if (final_addr != 0) {
                            if (parts[1] == "int") reply = std::to_string(pointer::read_int(final_addr));
                            else if (parts[1] == "float") reply = std::to_string(pointer::read_float(final_addr));
                            else if (parts[1] == "double") reply = std::to_string(pointer::read_double(final_addr));
                            else if (parts[1] == "qword") reply = std::to_string(pointer::read_qword(final_addr));
                        }
                    }
                }
                // 4. 直接地址写入: "write:int:十进制地址:数值"
                else if (parts[0] == "write" && parts.size() >= 4) {
                    uintptr_t addr = std::stoull(parts[2]);
                    if (parts[1] == "int") { pointer::write_int(addr, std::stoi(parts[3])); reply = "OK"; }
                    else if (parts[1] == "float") { pointer::write_float(addr, std::stof(parts[3])); reply = "OK"; }
                    else if (parts[1] == "double") { pointer::write_double(addr, std::stod(parts[3])); reply = "OK"; }
                    else if (parts[1] == "qword") { pointer::write_qword(addr, std::stoull(parts[3])); reply = "OK"; }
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

int main(int argc, char *argv[]) {
    if (argc >= 2) {
        int port = (argc >= 3) ? std::stoi(argv[2]) : 8899;
        return run_udp_service(argv[1], port);
    }

    std::cout << "用法: ./memory <目标包名> [端口号，默认8899]" << std::endl;
    return 0;
}
