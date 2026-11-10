#include <cstddef>

// 32-bit MinHook is compiled with <intrin.h> forced in (see cmake/ports/minhook), so clang
// lowers __movsb/__stosb inline there and no fallback is wanted (it would redefine a builtin).
#if !defined(_M_IX86)

// clang-cl occasionally leaves MinHook's MSVC __movsb intrinsic as an external
// when cross-compiling. MSVC normally lowers it inline, so provide the same
// semantics for the Linux-hosted Windows build.
extern "C" __declspec(noinline) void __movsb(
    unsigned char* destination,
    const unsigned char* source,
    std::size_t count)
{
    volatile unsigned char* output = destination;
    const volatile unsigned char* input = source;
    while (count-- != 0) {
        *output++ = *input++;
    }
}
#endif
