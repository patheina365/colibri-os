/* Colibri's file reader -- inside: the old and new ciphers of protected PDF files (crypt.c). Only for reading
   them: for anything secret of your own use a real library (Monocypher, in crypto/) */
#pragma once
#include <stdint.h>
#include <stddef.h>
void crypt_md5(const void *data, size_t n, unsigned char out[16]);
void crypt_rc4(const unsigned char *key, int key_n, unsigned char *data, size_t n);
void crypt_sha2(int bits, const void *data, size_t n, unsigned char *out);                         /* bits: 256, 384, 512 */
size_t crypt_aes_decrypt(const unsigned char *key, int bits, const unsigned char iv[16], unsigned char *data, size_t n, int padded);     /* in place -> bytes without the padding */
void crypt_aes_encrypt(const unsigned char *key, int bits, const unsigned char iv[16], unsigned char *data, size_t n);                   /* n: a multiple of 16 */
