/*
 * The old x87 CRT tangent loses precision while reducing angles near a
 * pole. Use fixed-point range reduction before calling the CRT kernel.
 */

#include <math.h>
#include <stdint.h>

/* floor(2**1600 * 2/pi), least significant word first. Truncating the
   constant to 1600 bits changes |x| * (2/pi) by less than 2**-576
   for any finite binary64 input. */
static const uint32_t two_over_pi[] = {
    0x8c6b47c4, 0x60e27bc0, 0xca73a8c9, 0x06061556, 0x4d732731,
    0x8dffd880, 0x14a06840, 0x6599855f, 0x5ee61b08, 0xa9e39161,
    0x9af4361d, 0xf0cfbc20, 0xfc7b6bab, 0x56033046, 0x1f8d5d08,
    0x6bfb5fb1, 0x8a5292ea, 0x3d0739f7, 0xebe5f17b, 0x7527bac7,
    0x9e5fea2d, 0x4f463f66, 0x27cb09b7, 0x6d367ecf, 0x5a0a6d1f,
    0xef2f118b, 0xde05980f, 0x1ff897ff, 0xbdf9283b, 0x9c845f8b,
    0x835339f4, 0x3991d639, 0xb45f7e41, 0xe99c7026, 0x2ebb4484,
    0xe88235f5, 0xb129a73e, 0xfe1deb1c, 0x09d1921c, 0x06492eea,
    0x424dd2e0, 0xb7246e3a, 0xdebbc561, 0xfe5163ab, 0x3c439041,
    0xdb629599, 0xf534ddc0, 0xfc2757d1, 0x4e441529, 0xa2f9836e,
};

#define TWO_OVER_PI_WORDS (sizeof(two_over_pi) / sizeof(*two_over_pi))

double
_Py_LegacyTan(double x)
{
    double absolute = fabs(x);
    if (!(absolute > 0x1.921fb54442d18p-1) || !isfinite(absolute)) {
        return tan(x);
    }

    int exponent;
    uint64_t mantissa = (uint64_t)(frexp(absolute, &exponent) * 0x1p53);
    uint32_t low = (uint32_t)mantissa;
    uint32_t high = (uint32_t)(mantissa >> 32);
    uint32_t product[TWO_OVER_PI_WORDS + 3];
    uint64_t carry = 0;
    for (unsigned i = 0; i < TWO_OVER_PI_WORDS; ++i) {
        uint64_t limb = (uint64_t)two_over_pi[i] * low + carry;
        product[i] = (uint32_t)limb;
        carry = limb >> 32;
    }
    product[TWO_OVER_PI_WORDS] = (uint32_t)carry;
    carry = 0;
    for (unsigned i = 0; i < TWO_OVER_PI_WORDS; ++i) {
        uint64_t limb = (uint64_t)two_over_pi[i] * high + product[i + 1] + carry;
        product[i + 1] = (uint32_t)limb;
        carry = limb >> 32;
    }
    product[TWO_OVER_PI_WORDS + 1] = (uint32_t)carry;
    product[TWO_OVER_PI_WORDS + 2] = 0;

    /* The product represents |x| * (2/pi). Read the integer parity and
       the first fractional bit to find the nearest multiple of pi/2. */
    int point = 32 * TWO_OVER_PI_WORDS + 53 - exponent;
    int top = (point - 1) / 32;
    int offset = (point - 1) % 32;
    uint64_t around_point = (uint64_t)product[top + 1] << 32 | product[top];
    unsigned nearest = (unsigned)(around_point >> offset) & 3;
    int round_up = nearest & 1;
    int odd_multiple = ((nearest >> 1) + round_up) & 1;

    /* Keep just the fraction. When rounding up, subtract it from 1 by
       taking the two's complement before masking off the integer bits. */
    if (round_up) {
        uint64_t add_one = 1;
        for (int i = 0; i <= top; ++i) {
            uint64_t limb = (uint32_t)~product[i] + add_one;
            product[i] = (uint32_t)limb;
            add_one = limb >> 32;
        }
    }
    product[top] &= UINT32_MAX >> (31 - offset);

    /* Scale from the highest nonzero word to retain precision near a
       pole. The product has fewer than 64 trailing zero bits, and the
       fraction always has over 600 bits, so it is nonzero. */
    while (product[top] == 0) {
        --top;
    }
    int leading = __builtin_clz(product[top]);
    uint64_t significant = (uint64_t)product[top] << 32;
    if (top > 0) {
        significant |= product[top - 1];
    }
    significant <<= leading;
    if (top > 1 && leading != 0) {
        significant |= product[top - 2] >> (32 - leading);
    }
    int scale = 32 * (top - 1) - leading - point + 1;
    double reduced = ldexp((double)(significant >> 1), scale) *
                     0x1.921fb54442d18p+0;
    if ((x < 0.0) != round_up) {
        reduced = -reduced;
    }
    double result = tan(reduced);
    return odd_multiple ? -1.0 / result : result;
}
