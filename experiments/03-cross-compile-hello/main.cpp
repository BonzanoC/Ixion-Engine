#include <bit>
#include <cstdint>
#include <iostream>

int main() {
    std::cout << "Hello, aarch64 from Ixion" << std::endl;
    std::cout << "sizeof(void*): " << sizeof(void*) << " bytes" << std::endl;
    std::cout << "sizeof(size_t): " << sizeof(std::size_t) << " bytes" << std::endl;

    if constexpr (std::endian::native == std::endian::little) {
        std::cout << "Endianness: Little-Endian" << std::endl;
    } else if constexpr (std::endian::native == std::endian::big) {
        std::cout << "Endianness: Big-Endian" << std::endl;
    } else {
        std::cout << "Endianness: Mixed" << std::endl;
    }

#if defined(__aarch64__)
    std::cout << "Target Arch Macro: __aarch64__" << std::endl;
#elif defined(__x86_64__) || defined(_M_X64)
    std::cout << "Target Arch Macro: x86_64" << std::endl;
#else
    std::cout << "Target Arch Macro: unknown" << std::endl;
#endif

    return 0;
}