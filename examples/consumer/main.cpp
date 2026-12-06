#include <cx/cx.hpp>

#include <cstdint>
#include <iostream>
#include <vector>

int main() {
    const std::vector<std::uint8_t> data = {'c', 'x', ' ', 'c', 'o', 'n', 's', 'u', 'm', 'e', 'r'};
    const cx::Report report = cx::analyze_bytes("consumer", data);
    std::cout << report.domain << " " << report.bounds.size() << "\n";
    return report.bounds.empty() ? 1 : 0;
}
