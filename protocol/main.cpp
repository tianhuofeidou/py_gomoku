#include "protocol/protocol.hpp"

#include <iostream>

int main(int argc, char** argv) {
    const int forwarded_argc = argc > 1 ? argc - 1 : 0;
    const char* const* forwarded_argv = argc > 1 ? argv + 1 : nullptr;
    return gomoku::protocol_main(forwarded_argc, forwarded_argv,
                                 std::cin, std::cout, std::cerr);
}
