#include "morse.h"

#define M(len, bits) ((uint16_t)(((unsigned)(len) << 6) | (unsigned)(bits)))

/* ITU-R M.1677-1 Morse table (LSB-first marks: bit 0 is first mark, 0=dit, 1=dah). */
static const uint16_t k_letters[26] = {
    M(2, 0x02u), /* A .-   */
    M(4, 0x01u), /* B -... */
    M(4, 0x05u), /* C -.-. */
    M(3, 0x01u), /* D -..  */
    M(1, 0x00u), /* E .    */
    M(4, 0x04u), /* F ..-. */
    M(3, 0x03u), /* G --.  */
    M(4, 0x00u), /* H .... */
    M(2, 0x00u), /* I ..   */
    M(4, 0x0Eu), /* J .--- */
    M(3, 0x05u), /* K -.-  */
    M(4, 0x02u), /* L .-.. */
    M(2, 0x03u), /* M --   */
    M(2, 0x01u), /* N -.   */
    M(3, 0x07u), /* O ---  */
    M(4, 0x06u), /* P .--. */
    M(4, 0x0Bu), /* Q --.- */
    M(3, 0x02u), /* R .-.  */
    M(3, 0x00u), /* S ...  */
    M(1, 0x01u), /* T -    */
    M(3, 0x04u), /* U ..-  */
    M(4, 0x08u), /* V ...- */
    M(3, 0x06u), /* W .--  */
    M(4, 0x09u), /* X -..- */
    M(4, 0x0Du), /* Y -.-- */
    M(4, 0x03u), /* Z --.. */
};

static const uint16_t k_digits[10] = {
    M(5, 0x1Fu), /* 0 ----- */
    M(5, 0x1Eu), /* 1 .---- */
    M(5, 0x1Cu), /* 2 ..--- */
    M(5, 0x18u), /* 3 ...-- */
    M(5, 0x10u), /* 4 ....- */
    M(5, 0x00u), /* 5 ..... */
    M(5, 0x01u), /* 6 -.... */
    M(5, 0x03u), /* 7 --... */
    M(5, 0x07u), /* 8 ---.. */
    M(5, 0x0Fu), /* 9 ----. */
};

static const char k_punct[] = ".,?/-";
static const uint16_t k_punct_code[5] = {
    M(6, 0x2Au), /* . .-.-.- */
    M(6, 0x33u), /* , --..-- */
    M(6, 0x0Cu), /* ? ..--.. */
    M(5, 0x09u), /* / -..-.  */
    M(6, 0x21u), /* - -....- */
};

uint16_t morse_encode(char ch)
{
    if (ch >= 'a' && ch <= 'z')
        ch = (char)(ch - 'a' + 'A');
    if (ch >= 'A' && ch <= 'Z')
        return k_letters[(unsigned)(ch - 'A')];
    if (ch >= '0' && ch <= '9')
        return k_digits[(unsigned)(ch - '0')];
    if (ch == ' ')
        return 0u;
    for (unsigned i = 0u; i < 5u; ++i) {
        if (k_punct[i] == ch)
            return k_punct_code[i];
    }
    return 0xFFFFu;
}

unsigned morse_format(char ch, char *out, size_t out_size)
{
    uint16_t code = morse_encode(ch);
    unsigned len = (unsigned)(code >> 6);
    unsigned bits = (unsigned)(code & 0x3Fu);
    unsigned n = 0u;
    if (code == 0u || code == 0xFFFFu) {
        if (out_size)
            out[0] = '\0';
        return 0u;
    }
    for (unsigned i = 0u; i < len && n + 1u < out_size; ++i)
        out[n++] = ((bits >> i) & 1u) ? '-' : '.';
    if (out_size)
        out[n] = '\0';
    return n;
}

unsigned morse_sanitize(const char *src, char *dst, unsigned max_len)
{
    if (!dst || !max_len)
        return 0u;
    unsigned n = 0u;
    if (src) {
        for (unsigned i = 0u; src[i] && n < max_len; ++i) {
            char c = src[i];
            if (morse_encode(c) == 0xFFFFu)
                continue;
            if (c >= 'a' && c <= 'z')
                c = (char)(c - 'a' + 'A');
            if (c == ' ' && (n == 0u || dst[n - 1u] == ' '))
                continue;
            dst[n++] = c;
        }
    }
    while (n > 0u && dst[n - 1u] == ' ')
        --n;
    dst[n] = '\0';
    return n;
}

#ifdef HOST_TEST
uint16_t morse_unit_ms(unsigned wpm)
{
    if (wpm < MORSE_WPM_MIN)
        wpm = MORSE_WPM_MIN;
    if (wpm > MORSE_WPM_MAX)
        wpm = MORSE_WPM_MAX;
    unsigned rem = 1200u;
    unsigned q = 0u;
    while (rem >= wpm) {
        rem -= wpm;
        ++q;
    }
    return (uint16_t)q;
}
#endif

uint32_t morse_unit_cycles(unsigned wpm)
{
    if (wpm < MORSE_WPM_MIN)
        wpm = MORSE_WPM_MIN;
    if (wpm > MORSE_WPM_MAX)
        wpm = MORSE_WPM_MAX;
    uint32_t rem = 57600000u; /* 1200 ms * 48000 cycles/ms */
    uint32_t q = 0u;
    while (rem >= wpm) {
        rem -= wpm;
        ++q;
    }
    return q;
}
