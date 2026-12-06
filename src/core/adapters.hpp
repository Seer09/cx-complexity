#pragma once

#include "cx/cx.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace cx::detail {

Domain detect_domain(std::string_view name, std::span<const std::uint8_t> data);
void apply_domain_adapter(Report& report,
                          std::span<const std::uint8_t> data,
                          Domain domain,
                          bool explicit_domain);

}  // namespace cx::detail
