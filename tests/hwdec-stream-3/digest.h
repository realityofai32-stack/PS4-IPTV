/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef HWDIAG_HOST_TEST
#include <openssl/sha.h>
static int digest(const void *p,size_t n,uint8_t out[32]) { return SHA256(p,n,out) ? 0 : -1; }
#else
#include <mbedtls/sha256.h>
static int digest(const void *p,size_t n,uint8_t out[32]) { return mbedtls_sha256_ret(p,n,out,0); }
#endif
static void to_hex(const uint8_t p[32],char out[65]) {
    const char *digits="0123456789abcdef";
    for(unsigned i=0;i<32;i++){out[2*i]=digits[p[i]>>4];out[2*i+1]=digits[p[i]&15];}out[64]=0;
}
