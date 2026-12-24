// Changes to mbedTLS's default configuration for the Xbox 360 (included by mbedtls/config.h).
#pragma once

// No files, sockets or clock ticks of mbedTLS's own, and no PSA layer.
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_FS_IO
#undef MBEDTLS_PSA_CRYPTO_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_SE_C
#undef MBEDTLS_HAVE_ASM
// x86 only
#undef MBEDTLS_PADLOCK_C
#undef MBEDTLS_AESNI_C

// Random numbers come from the console (net.cpp).
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
