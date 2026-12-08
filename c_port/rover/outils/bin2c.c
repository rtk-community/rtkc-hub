/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Engendre un fichier C contenant les octets d'un fichier binaire (les grilles RAF20 et RAC23
 * de releve, `include_bytes!` en Rust) : C23 sans `#embed` (absent de gcc 14 et de clang 18).
 * Usage : bin2c NOM fichier > sortie.c  →  const unsigned char NOM_BIN[]; const size_t NOM_LEN; */
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    if (argc != 3) {
        fputs("usage : bin2c NOM fichier\n", stderr);
        return 2;
    }
    FILE *f = fopen(argv[2], "rb");
    if (!f) {
        perror(argv[2]);
        return 1;
    }
    printf("/* Engendré par rover/outils/bin2c.c depuis %s : ne pas modifier. */\n", argv[2]);
    printf("#include <stddef.h>\n");
    printf("extern const unsigned char %s_BIN[];\nextern const size_t %s_LEN;\n", argv[1], argv[1]);
    printf("const unsigned char %s_BIN[] = {\n", argv[1]);
    size_t n = 0;
    int c;
    while ((c = fgetc(f)) != EOF) {
        printf("%u,", (unsigned)c);
        if (++n % 32 == 0) putchar('\n');
    }
    if (ferror(f)) {
        perror(argv[2]);
        return 1;
    }
    fclose(f);
    if (n == 0) printf("0");
    printf("};\nconst size_t %s_LEN = %zu;\n", argv[1], n);
    return 0;
}
