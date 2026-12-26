#ifndef MORSE_H
#define MORSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MORSE_WPM_MIN      5u
#define MORSE_WPM_MAX      30u
#define MORSE_WPM_DEFAULT  12u

/* Return ITU Morse bit pattern for an ASCII character:
 *   0       -> word space (' ')
 *   0xFFFF  -> unsupported character (ignored during transmission)
 *   else    -> (len << 6) | marks, len 1..6, bit i is 0 (dit) or 1 (dah). */
uint16_t morse_encode(char ch);

/* Format a character's Morse marks (e.g. "...", "---") into out (size >= 7).
 * Returns characters written. */
unsigned morse_format(char ch, char *out, size_t out_size);

/* Convert an ASCII message in place to uppercase supported characters,
 * dropping unsupported characters and trimming leading/trailing spaces.
 * Returns the sanitized length (<= max_len). */
unsigned morse_sanitize(const char *src, char *dst, unsigned max_len);

/* Standard PARIS unit duration in milliseconds (1200 / wpm, host tests). */
#ifdef HOST_TEST
uint16_t morse_unit_ms(unsigned wpm);
#endif

/* Standard PARIS unit duration in 48 MHz CPU cycles. */
uint32_t morse_unit_cycles(unsigned wpm);

#endif
