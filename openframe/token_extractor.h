#ifndef TOKEN_EXTRACTOR_H
#define TOKEN_EXTRACTOR_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Read the token file: a plain JWT (trailing whitespace ignored) is returned as is, anything else is decrypted (old format)
 * @param secret - 32-byte AES-256 key of the old format; NULL or empty uses the built-in legacy key
 * @param token_path - path to the token file (if NULL or empty, defaults to /etc/openframe/token.txt)
 * @return Decrypted token string (caller must free) or NULL on failure
 */
char* extract_token(const char* secret, const char* token_path);

#ifdef __cplusplus
}
#endif

#endif // TOKEN_EXTRACTOR_H 