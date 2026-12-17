#include <chrono>
#include <iostream>
#include <string>
#include <thread>

int main() {
    std::cout << "=thread-group-added,id=\"i1\"\n"
              << "~\"GNU gdb (FORGE Mock MI) 1.0\\n\"\n"
              << "(gdb)\n"
              << std::flush;

    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }

        std::size_t pos = 0;
        while (pos < line.size() && line[pos] >= '0' && line[pos] <= '9') {
            ++pos;
        }
        const std::string token = line.substr(0, pos);
        const std::string cmd = line.substr(pos);

        if (cmd.rfind("-file-exec-and-symbols", 0) == 0) {
            if (cmd.find("bad_symbols") != std::string::npos) {
                std::cout << token << "^error,msg=\"No symbol table is loaded.\",code=\"no-symbols\"\n"
                          << "(gdb)\n"
                          << std::flush;
            } else {
                std::cout << token << "^done\n"
                          << "(gdb)\n"
                          << std::flush;
            }
        } else if (cmd.rfind("-exec-arguments", 0) == 0) {
            std::cout << token << "^done\n"
                      << "(gdb)\n"
                      << std::flush;
        } else if (cmd.rfind("-break-insert", 0) == 0) {
            std::cout << token
                      << "^done,bkpt={number=\"1\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",file=\"main.cpp\",line=\"5\"}\n"
                      << "(gdb)\n"
                      << std::flush;
        } else if (cmd == "-exec-run") {
            std::cout << token << "^running\n"
                      << "*running,thread-id=\"all\"\n"
                      << "(gdb)\n"
                      << "@\"program output\\n\"\n"
                      << "*stopped,reason=\"breakpoint-hit\",disp=\"keep\",bkptno=\"1\",frame={addr=\"0x401122\",func=\"main\",file=\"main.cpp\",line=\"5\"},thread-id=\"1\",stopped-threads=\"all\"\n"
                      << "(gdb)\n"
                      << std::flush;
        } else if (cmd == "-split-chunk-test") {
            std::cerr << "mock gdb stderr diagnostic\n" << std::flush;
            std::cout << token << std::flush;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            std::cout << "^done,chunk=\"reassembled\"\n(gdb)\n" << std::flush;
        } else if (cmd == "-bad-command") {
            std::cout << token << "^error,msg=\"Undefined MI command: bad-command\"\n"
                      << "(gdb)\n"
                      << std::flush;
        } else if (cmd == "-gdb-exit") {
            std::cout << token << "^exit\n"
                      << std::flush;
            return 0;
        } else {
            std::cout << token << "^done\n"
                      << "(gdb)\n"
                      << std::flush;
        }
    }

    return 0;
}
