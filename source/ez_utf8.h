#pragma once
#ifndef ez_utf8_h
#define ez_utf8_h

#include <string.h>
#include <ctype.h>
#include <stdlib.h>

// ========================================================================================================================
// ◎ UTF-8 Cross-Platform Processing Guide (Modern Byte-Centric Pattern)
//     1. Data types and pointers strictly use standard 'char' and 'char*'.
//     2. Memory allocation and low-level copying operations directly use standard C library functions 
//        (e.g., strlen, strcpy) because they operate directly on Bytes.
//     3. When the actual user-perceived character count is required (e.g., UI display truncation, text length limits), 
//        use 'utf8_strlen()'.
//     4. Avoid using legacy macros like L, _T(), or uni(). Use standard double-quoted strings "" natively.
// ========================================================================================================================

// ■=== String Functions Mapping (Direct Standard C Library Wrapper) =======================================================
#define utf8_strcat(tar, sou)         strcat(tar, sou)
#define utf8_strncat(tar, sou, num)   strncat(tar, sou, num)
#define utf8_strcpy(tar, sou)         strcpy(tar, sou)
#define utf8_strncpy(tar, sou, num)   strncpy(tar, sou, num)
#define utf8_strcmp(s1, s2)           strcmp(s1, s2)
#define utf8_strncmp(s1, s2, num)     strncmp(s1, s2, num)
#define utf8_strchr(str, chr)         strchr(str, chr)
#define utf8_strstr(str, token)       strstr(str, token)
#define utf8_strdup(str)              strdup(str)
#define utf8_atoi(str)                atoi(str)

// Memory length in Bytes: Use this for memory allocations, memcpy, and network payloads.
#define utf8_bytes_len(str)           strlen(str)

// ■=== Core UTF-8 Utility Functions =======================================================================================

/**
 * Calculates the actual number of characters (code points) in a UTF-8 string.
 * Example: utf8_strlen("zbf_sequence") returns 12, utf8_strlen("zbf_序列") returns 6.
 */
inline size_t utf8_strlen(const char* s) {
    if (!s) return 0;
    size_t count = 0;
    while (*s) {
        // In UTF-8, continuation bytes always match the bit pattern 10xxxxxx (0x80 to 0xBF).
        // If a byte is NOT a continuation byte (i.e., (*s & 0xC0) != 0x80), it marks the start of a new character.
        if ((*s & 0xC0) != 0x80) {
            count++;
        }
        s++;
    }
    return count;
}

/**
 * Copies a specified number of actual characters safely from src to dest.
 * Prevents splitting a multi-byte UTF-8 character in half, avoiding text corruption.
 * @param count The maximum number of logical characters to copy.
 */
inline void utf8_strncpy_safely(char* dest, const char* src, size_t count) {
    if (!dest || !src || count == 0) return;
    size_t char_count = 0;
    while (*src) {
        if ((*src & 0xC0) != 0x80) {
            if (char_count >= count) break;
            char_count++;
        }
        *dest++ = *src++;
    }
    *dest = '\0';
}


/**
 * Validates if a character is within your strict whitelist.
 * Returns true if accepted, false otherwise.
 */
inline bool utf8_is_valid_char(unsigned char c) {
    // 1. Allow all Multi-byte UTF-8 characters (Chinese, Japanese, Emoji, etc.)
    // In UTF-8, any byte >= 0x80 (128) is part of a multi-byte character.
    if (c >= 0x80) return true;

    // 2. Strict Whitelist for ASCII range (0x00 - 0x7F)
    // Adjust this list to match your exact allowed characters
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
        return true; // Alphanumeric
    }
    
    if (c == '_' || c == '-' || c == ' ' || c == '.') {
        return true; // Safe punctuations
    }

    // Explicitly reject everything else (including your Delimiters like ',', '|', '\t', etc.)
    return false;
}

/**
 * Checks an entire string against the whitelist.
 * Returns true if the string is perfectly clean.
 */
inline bool utf8_validate_string(const char* str) {
    if (!str) return false;
    while (*str) {
        if (!utf8_is_valid_char((unsigned char)*str)) {
            return false; // Found an illegal character!
        }
        str++;
    }
    return true;
}

// ■=== Character Attribute Macros & Utilities (ASCII Range Safe) =========================================================
#define utf8_IsASCII(c)    (((c) & 0x80) == 0) // Checks if the byte falls within the standard ASCII spectrum.

inline int utf8_tolower(int c) { return tolower(c); }
inline int utf8_toupper(int c) { return toupper(c); }

#endif // ez_utf8_h