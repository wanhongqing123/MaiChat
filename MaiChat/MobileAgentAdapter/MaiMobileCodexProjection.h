#pragma once
#include <string>
#include <cstdint>
#include <string_view>

// Backend-private encoding of the existing neutral C++ conversation projection.
// Shared by Swift/JNI adapters; UI code never decodes original Rust item enums.
std::string maiMobileCodexDisplayEvents(std::string_view account, std::uint64_t generation, std::string_view thread,
                                        std::string_view nativeEnvelope);
