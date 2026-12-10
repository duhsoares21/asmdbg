/* Oraculo para os testes do emulador 8086 (tests/test_dos_cpu.py): executa a mesma operacao
   de 8/16 bits na CPU real do host e devolve resultado e FLAGS.

   Entrada (stdin), uma por linha:  op w a b cf
     op: add or adc sbb and sub xor cmp inc dec neg rol ror rcl rcr shl shr sar mul imul div idiv
     w : 8 ou 16;  a, b: operandos (b = contagem nos shifts; divisor no div);  cf: CF de entrada
     mul/imul/div/idiv: a = AX (8 bits) ou DX:AX (16 bits, 32 bits em a)
   Saida: "r1 r2 flags" (r2 = DX/AH quando houver; senao 0). */
#include <stdio.h>
#include <string.h>

typedef unsigned long long u64;

#define FL(cf) ((u64)0x202 | ((cf) ? 1 : 0))

#define BIN(sfx, mod, insn)                                                                     \
    asm volatile("push %[f]\n\tpopfq\n\t" insn sfx " %" mod "[b], %" mod "[a]\n\tpushfq\n\tpop %[f]" \
                 : [a] "+r"(a), [f] "+r"(fl) : [b] "r"(b) : "cc")
#define UN(sfx, mod, insn)                                                                      \
    asm volatile("push %[f]\n\tpopfq\n\t" insn sfx " %" mod "[a]\n\tpushfq\n\tpop %[f]"            \
                 : [a] "+r"(a), [f] "+r"(fl) : : "cc")
#define SH(sfx, mod, insn)                                                                      \
    asm volatile("push %[f]\n\tpopfq\n\t" insn sfx " %%cl, %" mod "[a]\n\tpushfq\n\tpop %[f]"      \
                 : [a] "+r"(a), [f] "+r"(fl) : "c"(b) : "cc")

static int run8(const char *op, unsigned a0, unsigned b0, int cf, unsigned *r1, unsigned *r2, u64 *flags) {
    unsigned char a = (unsigned char)a0, b = (unsigned char)b0;
    u64 fl = FL(cf);
    *r2 = 0;
    if (!strcmp(op, "add")) BIN("b", "b", "add");
    else if (!strcmp(op, "or")) BIN("b", "b", "or");
    else if (!strcmp(op, "adc")) BIN("b", "b", "adc");
    else if (!strcmp(op, "sbb")) BIN("b", "b", "sbb");
    else if (!strcmp(op, "and")) BIN("b", "b", "and");
    else if (!strcmp(op, "sub")) BIN("b", "b", "sub");
    else if (!strcmp(op, "xor")) BIN("b", "b", "xor");
    else if (!strcmp(op, "cmp")) BIN("b", "b", "cmp");
    else if (!strcmp(op, "inc")) UN("b", "b", "inc");
    else if (!strcmp(op, "dec")) UN("b", "b", "dec");
    else if (!strcmp(op, "neg")) UN("b", "b", "neg");
    else if (!strcmp(op, "rol")) SH("b", "b", "rol");
    else if (!strcmp(op, "ror")) SH("b", "b", "ror");
    else if (!strcmp(op, "rcl")) SH("b", "b", "rcl");
    else if (!strcmp(op, "rcr")) SH("b", "b", "rcr");
    else if (!strcmp(op, "shl")) SH("b", "b", "shl");
    else if (!strcmp(op, "shr")) SH("b", "b", "shr");
    else if (!strcmp(op, "sar")) SH("b", "b", "sar");
    else {
        unsigned short ax = (unsigned short)a0;
        if (!strcmp(op, "mul"))
            asm volatile("push %[f]\n\tpopfq\n\tmulb %[b]\n\tpushfq\n\tpop %[f]" : "+a"(ax), [f] "+r"(fl) : [b] "q"(b) : "cc");
        else if (!strcmp(op, "imul"))
            asm volatile("push %[f]\n\tpopfq\n\timulb %[b]\n\tpushfq\n\tpop %[f]" : "+a"(ax), [f] "+r"(fl) : [b] "q"(b) : "cc");
        else if (!strcmp(op, "div"))
            asm volatile("push %[f]\n\tpopfq\n\tdivb %[b]\n\tpushfq\n\tpop %[f]" : "+a"(ax), [f] "+r"(fl) : [b] "q"(b) : "cc");
        else if (!strcmp(op, "idiv"))
            asm volatile("push %[f]\n\tpopfq\n\tidivb %[b]\n\tpushfq\n\tpop %[f]" : "+a"(ax), [f] "+r"(fl) : [b] "q"(b) : "cc");
        else return 0;
        *r1 = ax;
        *flags = fl;
        return 1;
    }
    *r1 = a;
    *flags = fl;
    return 1;
}

static int run16(const char *op, unsigned a0, unsigned b0, int cf, unsigned *r1, unsigned *r2, u64 *flags) {
    unsigned short a = (unsigned short)a0, b = (unsigned short)b0;
    u64 fl = FL(cf);
    *r2 = 0;
    if (!strcmp(op, "add")) BIN("w", "w", "add");
    else if (!strcmp(op, "or")) BIN("w", "w", "or");
    else if (!strcmp(op, "adc")) BIN("w", "w", "adc");
    else if (!strcmp(op, "sbb")) BIN("w", "w", "sbb");
    else if (!strcmp(op, "and")) BIN("w", "w", "and");
    else if (!strcmp(op, "sub")) BIN("w", "w", "sub");
    else if (!strcmp(op, "xor")) BIN("w", "w", "xor");
    else if (!strcmp(op, "cmp")) BIN("w", "w", "cmp");
    else if (!strcmp(op, "inc")) UN("w", "w", "inc");
    else if (!strcmp(op, "dec")) UN("w", "w", "dec");
    else if (!strcmp(op, "neg")) UN("w", "w", "neg");
    else if (!strcmp(op, "rol")) { unsigned char c = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\trolw %%cl, %w[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(c) : "cc"); }
    else if (!strcmp(op, "ror")) { unsigned char c = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\trorw %%cl, %w[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(c) : "cc"); }
    else if (!strcmp(op, "rcl")) { unsigned char c = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\trclw %%cl, %w[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(c) : "cc"); }
    else if (!strcmp(op, "rcr")) { unsigned char c = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\trcrw %%cl, %w[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(c) : "cc"); }
    else if (!strcmp(op, "shl")) { unsigned char c = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\tshlw %%cl, %w[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(c) : "cc"); }
    else if (!strcmp(op, "shr")) { unsigned char c = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\tshrw %%cl, %w[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(c) : "cc"); }
    else if (!strcmp(op, "sar")) { unsigned char c = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\tsarw %%cl, %w[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(c) : "cc"); }
    else {
        unsigned short ax = (unsigned short)(a0 & 0xFFFF), dx = (unsigned short)(a0 >> 16);
        if (!strcmp(op, "mul"))
            asm volatile("push %[f]\n\tpopfq\n\tmulw %[b]\n\tpushfq\n\tpop %[f]" : "+a"(ax), "+d"(dx), [f] "+r"(fl) : [b] "r"(b) : "cc");
        else if (!strcmp(op, "imul"))
            asm volatile("push %[f]\n\tpopfq\n\timulw %[b]\n\tpushfq\n\tpop %[f]" : "+a"(ax), "+d"(dx), [f] "+r"(fl) : [b] "r"(b) : "cc");
        else if (!strcmp(op, "div"))
            asm volatile("push %[f]\n\tpopfq\n\tdivw %[b]\n\tpushfq\n\tpop %[f]" : "+a"(ax), "+d"(dx), [f] "+r"(fl) : [b] "r"(b) : "cc");
        else if (!strcmp(op, "idiv"))
            asm volatile("push %[f]\n\tpopfq\n\tidivw %[b]\n\tpushfq\n\tpop %[f]" : "+a"(ax), "+d"(dx), [f] "+r"(fl) : [b] "r"(b) : "cc");
        else return 0;
        *r1 = ax;
        *r2 = dx;
        *flags = fl;
        return 1;
    }
    *r1 = a;
    *flags = fl;
    return 1;
}

int main(void) {
    char op[16];
    unsigned w, a, b;
    int cf;
    while (scanf("%15s %u %u %u %d", op, &w, &a, &b, &cf) == 5) {
        unsigned r1 = 0, r2 = 0;
        u64 fl = 0;
        int ok = w == 8 ? run8(op, a, b, cf, &r1, &r2, &fl) : run16(op, a, b, cf, &r1, &r2, &fl);
        if (!ok) { printf("? 0 0\n"); continue; }
        printf("%u %u %llu\n", r1, r2, fl & 0xFFFF);
    }
    return 0;
}
