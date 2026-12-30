/*
 * Hardware AES-NI + PCLMULQDQ acceleration for mbedTLS 3.6.2 on Intel Atom Goldmont.
 * Strictly 128-bit XMM SSE4.2 / AES-NI / PCLMULQDQ intrinsics (zero AVX/YMM/ZMM).
 */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "mbedtls/build_info.h"

#if defined(MBEDTLS_AESNI_C) && defined(__x86_64__) && defined(__AES__) && defined(__PCLMUL__)

#include "aesni.h"

#include <cpuid.h>
#include <stdint.h>
#include <string.h>
#include <tmmintrin.h>
#include <wmmintrin.h>

int mbedtls_aesni_has_support(unsigned int what) {
    static int done = 0;
    static unsigned int c = 0;
    if (!done) {
        unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
        if (__get_cpuid(1, &eax, &ebx, &ecx, &edx)) {
            c = ecx;
        }
        done = 1;
    }
    return (c & what) != 0u;
}

static inline __m128i aes128_expand_step(__m128i k, __m128i kg) {
    kg = _mm_shuffle_epi32(kg, 0xFF);
    k = _mm_xor_si128(k, _mm_slli_si128(k, 4));
    k = _mm_xor_si128(k, _mm_slli_si128(k, 4));
    k = _mm_xor_si128(k, _mm_slli_si128(k, 4));
    return _mm_xor_si128(k, kg);
}

static void aesni_setkey_enc_128(unsigned char *rk, const unsigned char *key) {
    __m128i k = _mm_loadu_si128((const __m128i *)key);
    _mm_storeu_si128((__m128i *)(rk + 0 * 16), k);
    k = aes128_expand_step(k, _mm_aeskeygenassist_si128(k, 0x01)); _mm_storeu_si128((__m128i *)(rk +  1 * 16), k);
    k = aes128_expand_step(k, _mm_aeskeygenassist_si128(k, 0x02)); _mm_storeu_si128((__m128i *)(rk +  2 * 16), k);
    k = aes128_expand_step(k, _mm_aeskeygenassist_si128(k, 0x04)); _mm_storeu_si128((__m128i *)(rk +  3 * 16), k);
    k = aes128_expand_step(k, _mm_aeskeygenassist_si128(k, 0x08)); _mm_storeu_si128((__m128i *)(rk +  4 * 16), k);
    k = aes128_expand_step(k, _mm_aeskeygenassist_si128(k, 0x10)); _mm_storeu_si128((__m128i *)(rk +  5 * 16), k);
    k = aes128_expand_step(k, _mm_aeskeygenassist_si128(k, 0x20)); _mm_storeu_si128((__m128i *)(rk +  6 * 16), k);
    k = aes128_expand_step(k, _mm_aeskeygenassist_si128(k, 0x40)); _mm_storeu_si128((__m128i *)(rk +  7 * 16), k);
    k = aes128_expand_step(k, _mm_aeskeygenassist_si128(k, 0x80)); _mm_storeu_si128((__m128i *)(rk +  8 * 16), k);
    k = aes128_expand_step(k, _mm_aeskeygenassist_si128(k, 0x1B)); _mm_storeu_si128((__m128i *)(rk +  9 * 16), k);
    k = aes128_expand_step(k, _mm_aeskeygenassist_si128(k, 0x36)); _mm_storeu_si128((__m128i *)(rk + 10 * 16), k);
}

static inline void aes192_expand_step(__m128i *t1, __m128i *t3, __m128i t2) {
    t2 = _mm_shuffle_epi32(t2, 0x55);
    __m128i t4 = _mm_slli_si128(*t1, 4);
    *t1 = _mm_xor_si128(*t1, t4);
    t4 = _mm_slli_si128(t4, 4);
    *t1 = _mm_xor_si128(*t1, t4);
    t4 = _mm_slli_si128(t4, 4);
    *t1 = _mm_xor_si128(*t1, t4);
    *t1 = _mm_xor_si128(*t1, t2);
    t2 = _mm_shuffle_epi32(*t1, 0xFF);
    t4 = _mm_slli_si128(*t3, 4);
    *t3 = _mm_xor_si128(*t3, t4);
    *t3 = _mm_xor_si128(*t3, t2);
}

static void aesni_setkey_enc_192(unsigned char *rk, const unsigned char *key) {
    __m128i t1 = _mm_loadu_si128((const __m128i *)key);
    __m128i t3 = _mm_loadl_epi64((const __m128i *)(key + 16));
    _mm_storeu_si128((__m128i *)(rk + 0 * 16), t1);
    __m128i prev3 = t3;

    static const uint8_t rcon[8] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80};
    (void)rcon;
    /* Pair 0 */
    aes192_expand_step(&t1, &t3, _mm_aeskeygenassist_si128(t3, 0x01));
    _mm_storeu_si128((__m128i *)(rk +  1 * 16), _mm_castpd_si128(_mm_shuffle_pd(_mm_castsi128_pd(prev3), _mm_castsi128_pd(t1), 0)));
    _mm_storeu_si128((__m128i *)(rk +  2 * 16), _mm_castpd_si128(_mm_shuffle_pd(_mm_castsi128_pd(t1), _mm_castsi128_pd(t3), 1)));
    /* Pair 1 */
    aes192_expand_step(&t1, &t3, _mm_aeskeygenassist_si128(t3, 0x02));
    _mm_storeu_si128((__m128i *)(rk +  3 * 16), t1);
    prev3 = t3;
    aes192_expand_step(&t1, &t3, _mm_aeskeygenassist_si128(t3, 0x04));
    _mm_storeu_si128((__m128i *)(rk +  4 * 16), _mm_castpd_si128(_mm_shuffle_pd(_mm_castsi128_pd(prev3), _mm_castsi128_pd(t1), 0)));
    _mm_storeu_si128((__m128i *)(rk +  5 * 16), _mm_castpd_si128(_mm_shuffle_pd(_mm_castsi128_pd(t1), _mm_castsi128_pd(t3), 1)));
    /* Pair 2 */
    aes192_expand_step(&t1, &t3, _mm_aeskeygenassist_si128(t3, 0x08));
    _mm_storeu_si128((__m128i *)(rk +  6 * 16), t1);
    prev3 = t3;
    aes192_expand_step(&t1, &t3, _mm_aeskeygenassist_si128(t3, 0x10));
    _mm_storeu_si128((__m128i *)(rk +  7 * 16), _mm_castpd_si128(_mm_shuffle_pd(_mm_castsi128_pd(prev3), _mm_castsi128_pd(t1), 0)));
    _mm_storeu_si128((__m128i *)(rk +  8 * 16), _mm_castpd_si128(_mm_shuffle_pd(_mm_castsi128_pd(t1), _mm_castsi128_pd(t3), 1)));
    /* Pair 3 */
    aes192_expand_step(&t1, &t3, _mm_aeskeygenassist_si128(t3, 0x20));
    _mm_storeu_si128((__m128i *)(rk +  9 * 16), t1);
    prev3 = t3;
    aes192_expand_step(&t1, &t3, _mm_aeskeygenassist_si128(t3, 0x40));
    _mm_storeu_si128((__m128i *)(rk + 10 * 16), _mm_castpd_si128(_mm_shuffle_pd(_mm_castsi128_pd(prev3), _mm_castsi128_pd(t1), 0)));
    _mm_storeu_si128((__m128i *)(rk + 11 * 16), _mm_castpd_si128(_mm_shuffle_pd(_mm_castsi128_pd(t1), _mm_castsi128_pd(t3), 1)));
    /* Final */
    aes192_expand_step(&t1, &t3, _mm_aeskeygenassist_si128(t3, 0x80));
    _mm_storeu_si128((__m128i *)(rk + 12 * 16), t1);
}

static inline void aes256_expand_1(__m128i *t1, __m128i t2) {
    t2 = _mm_shuffle_epi32(t2, 0xFF);
    __m128i t4 = _mm_slli_si128(*t1, 4);
    *t1 = _mm_xor_si128(*t1, t4);
    t4 = _mm_slli_si128(t4, 4);
    *t1 = _mm_xor_si128(*t1, t4);
    t4 = _mm_slli_si128(t4, 4);
    *t1 = _mm_xor_si128(*t1, t4);
    *t1 = _mm_xor_si128(*t1, t2);
}

static inline void aes256_expand_2(__m128i t1, __m128i *t3) {
    __m128i t2 = _mm_shuffle_epi32(_mm_aeskeygenassist_si128(t1, 0x00), 0xAA);
    __m128i t4 = _mm_slli_si128(*t3, 4);
    *t3 = _mm_xor_si128(*t3, t4);
    t4 = _mm_slli_si128(t4, 4);
    *t3 = _mm_xor_si128(*t3, t4);
    t4 = _mm_slli_si128(t4, 4);
    *t3 = _mm_xor_si128(*t3, t4);
    *t3 = _mm_xor_si128(*t3, t2);
}

static void aesni_setkey_enc_256(unsigned char *rk, const unsigned char *key) {
    __m128i t1 = _mm_loadu_si128((const __m128i *)key);
    __m128i t3 = _mm_loadu_si128((const __m128i *)(key + 16));
    _mm_storeu_si128((__m128i *)(rk +  0 * 16), t1);
    _mm_storeu_si128((__m128i *)(rk +  1 * 16), t3);
    aes256_expand_1(&t1, _mm_aeskeygenassist_si128(t3, 0x01)); _mm_storeu_si128((__m128i *)(rk +  2 * 16), t1);
    aes256_expand_2(t1, &t3);                                  _mm_storeu_si128((__m128i *)(rk +  3 * 16), t3);
    aes256_expand_1(&t1, _mm_aeskeygenassist_si128(t3, 0x02)); _mm_storeu_si128((__m128i *)(rk +  4 * 16), t1);
    aes256_expand_2(t1, &t3);                                  _mm_storeu_si128((__m128i *)(rk +  5 * 16), t3);
    aes256_expand_1(&t1, _mm_aeskeygenassist_si128(t3, 0x04)); _mm_storeu_si128((__m128i *)(rk +  6 * 16), t1);
    aes256_expand_2(t1, &t3);                                  _mm_storeu_si128((__m128i *)(rk +  7 * 16), t3);
    aes256_expand_1(&t1, _mm_aeskeygenassist_si128(t3, 0x08)); _mm_storeu_si128((__m128i *)(rk +  8 * 16), t1);
    aes256_expand_2(t1, &t3);                                  _mm_storeu_si128((__m128i *)(rk +  9 * 16), t3);
    aes256_expand_1(&t1, _mm_aeskeygenassist_si128(t3, 0x10)); _mm_storeu_si128((__m128i *)(rk + 10 * 16), t1);
    aes256_expand_2(t1, &t3);                                  _mm_storeu_si128((__m128i *)(rk + 11 * 16), t3);
    aes256_expand_1(&t1, _mm_aeskeygenassist_si128(t3, 0x20)); _mm_storeu_si128((__m128i *)(rk + 12 * 16), t1);
    aes256_expand_2(t1, &t3);                                  _mm_storeu_si128((__m128i *)(rk + 13 * 16), t3);
    aes256_expand_1(&t1, _mm_aeskeygenassist_si128(t3, 0x40)); _mm_storeu_si128((__m128i *)(rk + 14 * 16), t1);
}

int mbedtls_aesni_setkey_enc(unsigned char *rk, const unsigned char *key, size_t bits) {
    switch (bits) {
    case 128: aesni_setkey_enc_128(rk, key); return 0;
    case 192: aesni_setkey_enc_192(rk, key); return 0;
    case 256: aesni_setkey_enc_256(rk, key); return 0;
    default:  return MBEDTLS_ERR_AES_INVALID_KEY_LENGTH;
    }
}

void mbedtls_aesni_inverse_key(unsigned char *invkey, const unsigned char *fwdkey, int nr) {
    _mm_storeu_si128((__m128i *)(invkey + 0 * 16),
                     _mm_loadu_si128((const __m128i *)(fwdkey + nr * 16)));
    for (int i = 1; i < nr; i++) {
        __m128i k = _mm_loadu_si128((const __m128i *)(fwdkey + (nr - i) * 16));
        _mm_storeu_si128((__m128i *)(invkey + i * 16), _mm_aesimc_si128(k));
    }
    _mm_storeu_si128((__m128i *)(invkey + nr * 16),
                     _mm_loadu_si128((const __m128i *)(fwdkey + 0 * 16)));
}

int mbedtls_aesni_crypt_ecb(mbedtls_aes_context *ctx, int mode,
                            const unsigned char input[16], unsigned char output[16]) {
    const unsigned char *rk = (const unsigned char *)(ctx->buf + ctx->rk_offset);
    int nr = ctx->nr;
    __m128i state = _mm_loadu_si128((const __m128i *)input);
    state = _mm_xor_si128(state, _mm_loadu_si128((const __m128i *)(rk + 0 * 16)));
    if (mode == MBEDTLS_AES_ENCRYPT) {
        for (int i = 1; i < nr; i++) {
            state = _mm_aesenc_si128(state, _mm_loadu_si128((const __m128i *)(rk + i * 16)));
        }
        state = _mm_aesenclast_si128(state, _mm_loadu_si128((const __m128i *)(rk + nr * 16)));
    } else {
        for (int i = 1; i < nr; i++) {
            state = _mm_aesdec_si128(state, _mm_loadu_si128((const __m128i *)(rk + i * 16)));
        }
        state = _mm_aesdeclast_si128(state, _mm_loadu_si128((const __m128i *)(rk + nr * 16)));
    }
    _mm_storeu_si128((__m128i *)output, state);
    return 0;
}

/* Standard Intel CLMUL GF(2^128) multiplication (bit-reflected GCM polynomial x^128 + x^7 + x^2 + x + 1) */
void mbedtls_aesni_gcm_mult(unsigned char c[16], const unsigned char a[16], const unsigned char b[16]) {
    const __m128i bswap = _mm_setr_epi8(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    __m128i A = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)a), bswap);
    __m128i B = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)b), bswap);

    __m128i t0 = _mm_clmulepi64_si128(A, B, 0x00);
    __m128i t1 = _mm_clmulepi64_si128(A, B, 0x10);
    __m128i t2 = _mm_clmulepi64_si128(A, B, 0x01);
    __m128i t3 = _mm_clmulepi64_si128(A, B, 0x11);

    t1 = _mm_xor_si128(t1, t2);
    t2 = _mm_slli_si128(t1, 8);
    t1 = _mm_srli_si128(t1, 8);
    __m128i lo = _mm_xor_si128(t0, t2);
    __m128i hi = _mm_xor_si128(t3, t1);

    /* Shift 256-bit product left by 1 bit to compensate for GCM bit-reflection */
    __m128i c1 = _mm_srli_epi32(lo, 31);
    __m128i c2 = _mm_srli_epi32(hi, 31);
    lo = _mm_slli_epi32(lo, 1);
    hi = _mm_slli_epi32(hi, 1);

    __m128i c1_hi = _mm_srli_si128(c1, 12);
    c1 = _mm_slli_si128(c1, 4);
    c2 = _mm_slli_si128(c2, 4);
    lo = _mm_or_si128(lo, c1);
    hi = _mm_or_si128(hi, _mm_or_si128(c2, c1_hi));

    /* First reduction phase (Intel Whitepaper Algorithm 5) */
    __m128i r1 = _mm_slli_epi32(lo, 31);
    __m128i r2 = _mm_slli_epi32(lo, 30);
    __m128i r3 = _mm_slli_epi32(lo, 25);
    r1 = _mm_xor_si128(r1, _mm_xor_si128(r2, r3));
    __m128i r1_hi = _mm_srli_si128(r1, 4);
    __m128i r1_lo = _mm_slli_si128(r1, 12);
    lo = _mm_xor_si128(lo, r1_lo);

    /* Second reduction phase */
    __m128i s1 = _mm_srli_epi32(lo, 1);
    __m128i s2 = _mm_srli_epi32(lo, 2);
    __m128i s3 = _mm_srli_epi32(lo, 7);
    __m128i res = _mm_xor_si128(hi, _mm_xor_si128(lo, _mm_xor_si128(r1_hi, _mm_xor_si128(s1, _mm_xor_si128(s2, s3)))));

    _mm_storeu_si128((__m128i *)c, _mm_shuffle_epi8(res, bswap));
}

#endif /* MBEDTLS_AESNI_C && __x86_64__ && __AES__ && __PCLMUL__ */
