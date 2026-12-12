// CVE-2019-18397: more isolate initiators (U+2066 LRI) than FRIBIDI_BIDI_MAX_EXPLICIT_LEVEL overflowed a stack array in
// fribidi_get_par_embedding_levels_ex (FriBidi 1.0.0 - 1.0.7). Built with AddressSanitizer by check.sh.
#include <fribidi.h>
#include <stdio.h>

int main(void) {
    enum { N = 400 };
    FriBidiChar text[N];
    FriBidiCharType types[N];
    FriBidiBracketType brackets[N];
    FriBidiLevel levels[N];
    for (int i = 0; i < N; i++) text[i] = i % 2 ? 0x05D0 : 0x2066;   // LRI, Hebrew alef, ...
    fribidi_get_bidi_types(text, N, types);
    fribidi_get_bracket_types(text, N, types, brackets);
    FriBidiParType dir = FRIBIDI_PAR_ON;
    FriBidiLevel max = fribidi_get_par_embedding_levels_ex(types, brackets, N, &dir, levels);
    printf("levels computed (max %d)\n", (int) max);
    return 0;
}
