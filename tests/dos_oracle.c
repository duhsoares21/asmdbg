/* Oraculo para os testes do emulador 8086/386 (tests/test_dos_cpu.py e tests/test_dos_386.py): executa a
   mesma operacao de 8/16/32 bits na CPU real do host e devolve resultado e FLAGS.

   Entrada (stdin), uma por linha:  op w a b cf [c]
     op: add or adc sbb and sub xor cmp inc dec neg rol ror rcl rcr shl shr sar mul imul div idiv
         e (X8, w = 16 ou 32) bt bts btr btc bsf bsr imul2 shld shrd
     w : 8, 16 ou 32;  a, b: operandos (b = contagem nos shifts; divisor no div; indice no bt;
         fonte no bsf/bsr/shld/shrd, com a = destino);  cf: CF de entrada;  c: contagem do shld/shrd
     mul/imul/div/idiv: a = AX (8 bits), DX:AX (16 bits, 32 bits em a) ou EDX:EAX (32 bits, 64 em a)
   Saida: "r1 r2 flags" (r2 = DX/AH/EDX quando houver; senao 0). */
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

#define SHD(sfx, mod, insn)                                                                     \
    asm volatile("push %[f]\n\tpopfq\n\t" insn sfx " %%cl, %" mod "[b], %" mod "[a]\n\tpushfq\n\tpop %[f]" \
                 : [a] "+r"(a), [f] "+r"(fl) : [b] "r"(b), "c"(c) : "cc")

/* X8: instrucoes de 386 (16 bits) */
static int run16x(const char *op, unsigned a0, unsigned b0, unsigned c0, int cf, unsigned *r1, u64 *flags) {
    unsigned short a = (unsigned short)a0, b = (unsigned short)b0;
    unsigned char c = (unsigned char)c0;
    u64 fl = FL(cf);
    if (!strcmp(op, "bt")) BIN("w", "w", "bt");
    else if (!strcmp(op, "bts")) BIN("w", "w", "bts");
    else if (!strcmp(op, "btr")) BIN("w", "w", "btr");
    else if (!strcmp(op, "btc")) BIN("w", "w", "btc");
    else if (!strcmp(op, "bsf")) BIN("w", "w", "bsf");
    else if (!strcmp(op, "bsr")) BIN("w", "w", "bsr");
    else if (!strcmp(op, "imul2")) BIN("w", "w", "imul");
    else if (!strcmp(op, "shld")) SHD("w", "w", "shld");
    else if (!strcmp(op, "shrd")) SHD("w", "w", "shrd");
    else return 0;
    *r1 = a;
    *flags = fl;
    return 1;
}

static int run32(const char *op, u64 a0, unsigned b0, unsigned c0, int cf, u64 *r1, u64 *r2, u64 *flags) {
    unsigned a = (unsigned)a0, b = b0;
    unsigned char c = (unsigned char)c0;
    u64 fl = FL(cf);
    *r2 = 0;
    if (!strcmp(op, "add")) BIN("l", "k", "add");
    else if (!strcmp(op, "or")) BIN("l", "k", "or");
    else if (!strcmp(op, "adc")) BIN("l", "k", "adc");
    else if (!strcmp(op, "sbb")) BIN("l", "k", "sbb");
    else if (!strcmp(op, "and")) BIN("l", "k", "and");
    else if (!strcmp(op, "sub")) BIN("l", "k", "sub");
    else if (!strcmp(op, "xor")) BIN("l", "k", "xor");
    else if (!strcmp(op, "cmp")) BIN("l", "k", "cmp");
    else if (!strcmp(op, "inc")) UN("l", "k", "inc");
    else if (!strcmp(op, "dec")) UN("l", "k", "dec");
    else if (!strcmp(op, "neg")) UN("l", "k", "neg");
    else if (!strcmp(op, "bt")) BIN("l", "k", "bt");
    else if (!strcmp(op, "bts")) BIN("l", "k", "bts");
    else if (!strcmp(op, "btr")) BIN("l", "k", "btr");
    else if (!strcmp(op, "btc")) BIN("l", "k", "btc");
    else if (!strcmp(op, "bsf")) BIN("l", "k", "bsf");
    else if (!strcmp(op, "bsr")) BIN("l", "k", "bsr");
    else if (!strcmp(op, "imul2")) BIN("l", "k", "imul");
    else if (!strcmp(op, "shld")) SHD("l", "k", "shld");
    else if (!strcmp(op, "shrd")) SHD("l", "k", "shrd");
    else if (!strcmp(op, "rol")) { unsigned char k = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\troll %%cl, %k[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(k) : "cc"); }
    else if (!strcmp(op, "ror")) { unsigned char k = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\trorl %%cl, %k[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(k) : "cc"); }
    else if (!strcmp(op, "rcl")) { unsigned char k = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\trcll %%cl, %k[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(k) : "cc"); }
    else if (!strcmp(op, "rcr")) { unsigned char k = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\trcrl %%cl, %k[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(k) : "cc"); }
    else if (!strcmp(op, "shl")) { unsigned char k = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\tshll %%cl, %k[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(k) : "cc"); }
    else if (!strcmp(op, "shr")) { unsigned char k = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\tshrl %%cl, %k[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(k) : "cc"); }
    else if (!strcmp(op, "sar")) { unsigned char k = (unsigned char)b0; asm volatile("push %[f]\n\tpopfq\n\tsarl %%cl, %k[a]\n\tpushfq\n\tpop %[f]" : [a] "+r"(a), [f] "+r"(fl) : "c"(k) : "cc"); }
    else {
        unsigned eax = (unsigned)a0, edx = (unsigned)(a0 >> 32);
        if (!strcmp(op, "mul"))
            asm volatile("push %[f]\n\tpopfq\n\tmull %[b]\n\tpushfq\n\tpop %[f]" : "+a"(eax), "+d"(edx), [f] "+r"(fl) : [b] "r"(b) : "cc");
        else if (!strcmp(op, "imul"))
            asm volatile("push %[f]\n\tpopfq\n\timull %[b]\n\tpushfq\n\tpop %[f]" : "+a"(eax), "+d"(edx), [f] "+r"(fl) : [b] "r"(b) : "cc");
        else if (!strcmp(op, "div"))
            asm volatile("push %[f]\n\tpopfq\n\tdivl %[b]\n\tpushfq\n\tpop %[f]" : "+a"(eax), "+d"(edx), [f] "+r"(fl) : [b] "r"(b) : "cc");
        else if (!strcmp(op, "idiv"))
            asm volatile("push %[f]\n\tpopfq\n\tidivl %[b]\n\tpushfq\n\tpop %[f]" : "+a"(eax), "+d"(edx), [f] "+r"(fl) : [b] "r"(b) : "cc");
        else return 0;
        *r1 = eax;
        *r2 = edx;
        *flags = fl;
        return 1;
    }
    *r1 = a;
    *flags = fl;
    return 1;
}

int main(void) {
    char line[256], op[16];
    unsigned w, b, c;
    unsigned long long a;
    int cf;
    while (fgets(line, sizeof line, stdin)) {
        c = 0;
        if (sscanf(line, "%15s %u %llu %u %d %u", op, &w, &a, &b, &cf, &c) < 5) continue;
        u64 r1 = 0, r2 = 0, fl = 0;
        unsigned x1 = 0, x2 = 0;
        int ok;
        if (w == 32) ok = run32(op, a, b, c, cf, &r1, &r2, &fl);
        else {
            ok = w == 8 ? run8(op, (unsigned)a, b, cf, &x1, &x2, &fl) : run16(op, (unsigned)a, b, cf, &x1, &x2, &fl);
            if (!ok && w == 16) ok = run16x(op, (unsigned)a, b, c, cf, &x1, &fl);
            r1 = x1;
            r2 = x2;
        }
        if (!ok) { printf("? 0 0\n"); continue; }
        printf("%llu %llu %llu\n", r1, r2, fl & 0xFFFF);
    }
    return 0;
}
