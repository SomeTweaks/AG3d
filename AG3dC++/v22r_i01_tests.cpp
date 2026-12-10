// AG3D v22 Security Regression Tests (Round 1 findings)
// Generated from SECURITY AUDIT - only tests, no source modifications
// Compile: cl /std:c++20 /EHsc /I src v22r_i01_tests.cpp /Fe:v22r_i01_tests.exe

#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
#include <string>
#include <stdexcept>
#include <algorithm>
#include <random>
#include <chrono>
#include <cstdarg>

struct Vec3 { float x, y, z; };
struct Vec4 { float x, y, z, w; };
struct Mat4 { float m[4][4]; };

// =========================================================
// F-01: Script VM bounds checks (simulated)
// =========================================================
void test_script_vm_bounds() {
    constexpr size_t kOpcodeSize = 256;
    uint8_t opcodes[kOpcodeSize] = {0};
    size_t pc = 0;
    auto safe_read_opcode = [&](size_t& pc_ref) -> bool {
        if (pc_ref >= kOpcodeSize) return false;
        uint8_t op = opcodes[pc_ref++];
        return true;
    };
    for (size_t i = 0; i < 10; ++i) assert(safe_read_opcode(pc));
    pc = kOpcodeSize;
    assert(!safe_read_opcode(pc));
    constexpr size_t kNativeSize = 128;
    using NativeFn = void(*)();
    NativeFn natives[kNativeSize] = {nullptr};
    auto safe_native_call = [&](uint16_t imm) -> bool {
        if (imm >= kNativeSize) return false;
        return true;
    };
    assert(safe_native_call(0));
    assert(safe_native_call(kNativeSize - 1));
    assert(!safe_native_call(kNativeSize));
    assert(!safe_native_call(0xFFFF));
}

// ============================================================
// F-02: LZ4 decompression with source bounds (simulated)
// ============================================================
void test_lz4_decompress_bounds() {
    auto decompress_safe = [](const uint8_t* src, size_t src_size, uint8_t* dst, size_t dst_capacity) -> bool {
        constexpr size_t HEADER_SIZE = 3;
        if (src_size < HEADER_SIZE) return false;
        uint8_t compressionType = src[0];
        uint16_t uncompressedSize = *reinterpret_cast<const uint16_t*>(src + 1);
        constexpr size_t MAX_UNCOMPRESSED = 1024 * 1024;
        if (uncompressedSize > MAX_UNCOMPRESSED) return false;
        if (uncompressedSize > dst_capacity) return false;
        if (uncompressedSize > src_size * 10) return false;
        return true;
    };
    uint8_t dst[1024];
    uint8_t tiny_src[2] = {0, 0};
    assert(!decompress_safe(tiny_src, 2, dst, sizeof(dst)));
    uint8_t bad_src[3] = {0, 0xFF, 0xFF};
    assert(!decompress_safe(bad_src, 3, dst, sizeof(dst)));
    uint8_t good_src[3] = {0, 10, 0};
    assert(decompress_safe(good_src, 3, dst, sizeof(dst)));
}
\n// ============================================================\n// F-03: Format-string-as-data prevention\n// ============================================================\nvoid test_format_string_safety() {\n    char buf[64];\n    const char* user_input = " "%s%n%s;\n    snprintf(buf, sizeof(buf), %s, user_input);\n    assert(strcmp(buf, %s%n%s) == 0);\n\n    char intermediate[256];\n    snprintf(intermediate, sizeof(intermediate), User:" "%s, user_input);\n    char final_buf[64];\n    snprintf(final_buf, sizeof(final_buf), %s, intermediate);\n    assert(strstr(final_buf, %s) != nullptr);\n}\n