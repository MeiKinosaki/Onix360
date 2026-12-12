#include "onix360/version.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

int main() {
    const std::string expected =
        std::to_string(onix360::version::major) + "." +
        std::to_string(onix360::version::minor) + "b";
    if (onix360::version::patch != 0U) {
        std::cerr << "Two-component beta versions must keep patch at zero\\n";
        return EXIT_FAILURE;
    }
    if (expected != onix360::version::string) {
        std::cerr << "Version string does not match numeric version components\n";
        return EXIT_FAILURE;
    }
    const std::wstring expected_display = L"v" +
        std::to_wstring(onix360::version::major) + L"." +
        std::to_wstring(onix360::version::minor) + L"b";
    if (expected_display != onix360::version::display) {
        std::cerr << "Display version does not match numeric version components\n";
        return EXIT_FAILURE;
    }
    std::cout << "Onix360 version metadata is consistent: "
              << onix360::version::string << '\\n';
    return EXIT_SUCCESS;
}
