/*
 * mbedTLS 3.6.2 configuration for Tesla MCU2 Intel Atom A3950 (Goldmont).
 * Enables hardware AES-NI + PCLMULQDQ (128-bit XMM only, zero AVX/YMM) to
 * accelerate ICCOA AES-128-GCM RTP video/audio decryption by ~20x on Atom.
 */
#ifndef CARWITH_MBEDTLS_CONFIG_ATOM_H
#define CARWITH_MBEDTLS_CONFIG_ATOM_H

#define MBEDTLS_PLATFORM_C
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_CTR_DRBG_C
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT

/* Core multiprecision math & NIST P-256 (secp256r1) */
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_NIST_OPTIM
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C

/* SHA-256, HMAC-SHA256 (via MD), HKDF-SHA256, AES-128-GCM */
#define MBEDTLS_MD_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_HKDF_C
#define MBEDTLS_AES_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_GCM_C

#if defined(__x86_64__) && defined(__AES__) && defined(__PCLMUL__)
#define MBEDTLS_AESNI_C
#define MBEDTLS_HAVE_ASM
#endif

#endif /* CARWITH_MBEDTLS_CONFIG_ATOM_H */
