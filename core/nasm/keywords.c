/*
 * nasm/keywords.c — mnemonics, prefixes and other keywords of NASM. See keywords.h.
 */
#include "nasm/keywords.h"

#include <string.h>

static const char GENERAL_PURPOSE[] =
    "aaa aad aam aas adc adcx add adox and andn bextr blsi blsmsk blsr bsf bsr bswap bt btc btr "
    "bts bzhi call cbw cdq cdqe clac clc cld clflush clflushopt cli clts clwb cmc cmp cmps cmpsb "
    "cmpsw cmpsd cmpsq cmpxchg cmpxchg8b cmpxchg16b cpuid cqo crc32 cwd cwde daa das dec div "
    "endbr32 endbr64 enter hlt idiv imul in inc ins insb insw insd int int1 int3 into invd invlpg "
    "iret iretd iretq iretw jmp jcxz jecxz jrcxz lahf lar lea leave lfence lgdt lidt lldt lmsw "
    "lods lodsb lodsw lodsd lodsq loop loope loopne loopz loopnz lsl ltr lzcnt mfence monitor mov "
    "movbe movs movsb movsw movsd movsq movsx movsxd movzx mul mulx mwait neg nop not or out outs "
    "outsb outsw outsd pause pdep pext pop popa popad popcnt popf popfd popfq prefetch "
    "prefetchnta prefetcht0 prefetcht1 prefetcht2 prefetchw push pusha pushad pushf pushfd "
    "pushfq rcl rcr rdmsr rdpmc rdrand rdseed rdtsc rdtscp ret retn retf retq rol ror rorx sahf "
    "sal sar sarx sbb scas scasb scasw scasd scasq sfence sgdt shl shld shlx shr shrd shrx sidt "
    "sldt smsw stac stc std sti stos stosb stosw stosd stosq str sub swapgs syscall sysenter "
    "sysexit sysret test tzcnt ud0 ud1 ud2 ud2a ud2b verr verw wait fwait wbinvd wrmsr xadd xchg "
    "xgetbv xlat xlatb xor xrstor xrstor64 xsave xsave64 xsaveopt xsetbv fxsave fxsave64 fxrstor "
    "fxrstor64 ldmxcsr stmxcsr emms femms";

static const char X87[] =
    "fld fst fstp fild fist fistp fisttp fbld fbstp fadd faddp fiadd fsub fsubp fsubr fsubrp "
    "fisub fisubr fmul fmulp fimul fdiv fdivp fdivr fdivrp fidiv fidivr fcom fcomp fcompp fcomi "
    "fcomip fucom fucomp fucompp fucomi fucomip ficom ficomp ftst fxam fld1 fldz fldpi fldl2e "
    "fldl2t fldlg2 fldln2 fchs fabs fsqrt fsin fcos fsincos fptan fpatan f2xm1 fyl2x fyl2xp1 "
    "fscale frndint fxtract fprem fprem1 fxch finit fninit fclex fnclex fstcw fnstcw fldcw fstsw "
    "fnstsw fstenv fnstenv fldenv fsave fnsave frstor ffree ffreep fincstp fdecstp fnop fcmovb "
    "fcmove fcmovbe fcmovu fcmovnb fcmovne fcmovnbe fcmovnu";

static const char SSE[] =
    "movss movsd movaps movapd movups movupd movd movq movdqa movdqu movhps movlps movhpd movlpd "
    "movhlps movlhps movmskps movmskpd movntps movntpd movntdq movntdqa movnti movddup movshdup "
    "movsldup lddqu maskmovdqu maskmovq movdq2q movq2dq comiss comisd ucomiss ucomisd cvtsi2ss "
    "cvtsi2sd cvtss2si cvtsd2si cvttss2si cvttsd2si cvtss2sd cvtsd2ss cvtdq2ps cvtps2dq cvttps2dq "
    "cvtdq2pd cvtpd2dq cvttpd2dq cvtps2pd cvtpd2ps cvtpi2ps cvtps2pi cvttps2pi cvtpi2pd cvtpd2pi "
    "cvttpd2pi shufps shufpd unpcklps unpckhps unpcklpd unpckhpd blendps blendpd blendvps "
    "blendvpd dpps dppd haddps haddpd hsubps hsubpd addsubps addsubpd extractps insertps roundss "
    "roundsd roundps roundpd pand pandn por pxor ptest pshufd pshufb pshufhw pshuflw pshufw "
    "pslldq psrldq pmovmskb pavgb pavgw psadbw pmaddwd pmaddubsw pmulhw pmulhuw pmulhrsw pmuludq "
    "pmuldq pmullw pmulld packsswb packssdw packuswb packusdw palignr pblendw pblendvb pextrb "
    "pextrw pextrd pextrq pinsrb pinsrw pinsrd pinsrq pabsb pabsw pabsd psignb psignw psignd "
    "phaddw phaddd phaddsw phsubw phsubd phsubsw phminposuw mpsadbw pclmulqdq aesenc aesenclast "
    "aesdec aesdeclast aesimc aeskeygenassist pcmpestri pcmpestrm pcmpistri pcmpistrm sha1rnds4 "
    "sha256rnds2";

/* AVX forms that are not simply "v" + an SSE mnemonic. */
static const char AVX_ONLY[] =
    "vldmxcsr vstmxcsr vzeroupper vzeroall vbroadcastss vbroadcastsd vbroadcastf128 vperm2f128 "
    "vperm2i128 vinsertf128 vextractf128 vinserti128 vextracti128 vpermilps vpermilpd vpermd "
    "vpermq vpermps vpermpd vpbroadcastb vpbroadcastw vpbroadcastd vpbroadcastq vmaskmovps "
    "vmaskmovpd vpmaskmovd vpmaskmovq vcvtph2ps vcvtps2ph vtestps vtestpd vpsllvd vpsllvq "
    "vpsrlvd vpsrlvq vpsravd";

/* The condition codes of jcc, setcc and cmovcc, with all their NASM spellings. */
static const char CONDITIONS[] =
    "o no b c nae ae nb nc e z ne nz be na a nbe s ns p pe np po l nge ge nl le ng g nle";

/* Calls `visit` with each space-separated word of `words`. */
static void each_word(const char *words, void (*visit)(void *context, Str word), void *context) {
    Str text = str_from_cstr(words);
    size_t at = 0;
    while (at < text.length) {
        while (at < text.length && text.data[at] == ' ') {
            at += 1;
        }
        size_t start = at;
        while (at < text.length && text.data[at] != ' ') {
            at += 1;
        }
        if (at > start) {
            visit(context, str_slice(text, start, at));
        }
    }
}

typedef struct {
    Arena *arena;
    Map *set;
    const char *prefix;
} Adding;

static void add_word(void *context, Str word) {
    Adding *adding = context;
    Str full = adding->prefix[0] == '\0'
                   ? word
                   : str_format(adding->arena, "%s%.*s", adding->prefix, STR_PRINT(word));
    map_put(adding->set, full, (void *)full.data);
}

static void add_words(Map *set, Arena *arena, const char *prefix, const char *words) {
    Adding adding = { arena, set, prefix };
    each_word(words, add_word, &adding);
}

/* Every combination of a stem and a suffix: "add" x "ss sd ps pd". */
static void add_products(Map *set, Arena *arena, const char *stems, const char *suffixes) {
    Str text = str_from_cstr(stems);
    size_t at = 0;
    while (at < text.length) {
        size_t start = at;
        while (at < text.length && text.data[at] != ' ') {
            at += 1;
        }
        char stem[32];
        size_t length = at - start < sizeof stem - 1 ? at - start : sizeof stem - 1;
        memcpy(stem, text.data + start, length);
        stem[length] = '\0';
        add_words(set, arena, stem, suffixes);
        at += 1;
    }
}

/* AVX: "v" + every mnemonic so far that is not general purpose, x87 (f...), a jump, a set
   or a cmov. */
static void add_vex_forms(Map *set, Arena *arena, const Map *general_purpose) {
    size_t count = set->entries.count;
    for (size_t i = 0; i < count; i++) {
        Str word = ((MapEntry *)vec_at(&set->entries, i))->key;
        if (str_starts_with(word, STR_LIT("f")) || str_starts_with(word, STR_LIT("j"))
            || str_starts_with(word, STR_LIT("set")) || str_starts_with(word, STR_LIT("cmov"))
            || map_get(general_purpose, word) != nullptr) {
            continue;
        }
        Str vex = str_format(arena, "v%.*s", STR_PRINT(word));
        map_put(set, vex, (void *)vex.data);
    }
}

void nasm_keywords_init(NasmKeywords *keywords, Arena *arena) {
    Map *set = &keywords->mnemonics;
    map_init(set, arena);
    Map general_purpose;
    map_init(&general_purpose, arena);
    add_words(&general_purpose, arena, "", GENERAL_PURPOSE);

    add_words(set, arena, "", GENERAL_PURPOSE);
    add_words(set, arena, "", X87);
    add_words(set, arena, "", SSE);
    add_products(set, arena, "j set cmov", CONDITIONS);
    add_products(set, arena, "add sub mul div min max sqrt rcp rsqrt cmp", "ss sd ps pd");
    add_products(set, arena, "and andn or xor", "ps pd");
    add_products(set, arena, "cmpeq cmplt cmple cmpunord cmpneq cmpnlt cmpnle cmpord",
                 "ss sd ps pd");
    add_products(set, arena, "padd psub pcmpeq pcmpgt", "b w d q");
    add_words(set, arena, "", "paddsb paddsw paddusb paddusw psubsb psubsw psubusb psubusw");
    add_words(set, arena, "", "psllw pslld psllq psrlw psrld psrlq psraw psrad");
    add_products(set, arena, "punpckl punpckh", "bw wd dq qdq");
    add_products(set, arena, "pmin pmax", "sb sw sd ub uw ud");
    add_products(set, arena, "pmovsx pmovzx", "bw bd bq wd wq dq");
    add_vex_forms(set, arena, &general_purpose);
    add_words(set, arena, "", AVX_ONLY);
    add_products(set, arena, "vfmadd132 vfmadd213 vfmadd231 vfmsub132 vfmsub213 vfmsub231 "
                             "vfnmadd132 vfnmadd213 vfnmadd231 vfnmsub132 vfnmsub213 vfnmsub231",
                 "ss sd ps pd");
    add_products(set, arena, "vfmaddsub132 vfmaddsub213 vfmaddsub231 vfmsubadd132 vfmsubadd213 "
                             "vfmsubadd231", "ps pd");
}

bool nasm_is_mnemonic(const NasmKeywords *keywords, Str word) {
    return map_get(&keywords->mnemonics, word) != nullptr;
}

static bool is_one_of(Str word, const char *const *words, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (str_equal(word, str_from_cstr(words[i]))) {
            return true;
        }
    }
    return false;
}

bool nasm_is_prefix(Str word) {
    static const char *const prefixes[] = {
        "lock", "rep", "repe", "repz", "repne", "repnz", "xacquire", "xrelease", "bnd", "nobnd",
        "o16", "o32", "o64", "a16", "a32", "a64", "rex", "rex.w", "evex", "vex", "vex2", "vex3",
        "wait",
    };
    return is_one_of(word, prefixes, sizeof prefixes / sizeof prefixes[0]);
}

bool nasm_is_directive_word(Str word) {
    static const char *const directives[] = {
        "section", "segment", "global", "extern", "common", "static", "required", "bits", "use16",
        "use32", "use64", "default", "absolute", "cpu", "float", "org", "warning", "sectalign",
        "list", "map", "debug", "gprefix", "gpostfix", "lprefix", "lpostfix", "group", "uppercase",
    };
    return is_one_of(word, directives, sizeof directives / sizeof directives[0]);
}

/* The size of `word` in a list of keywords whose sizes are 1, 2, 4, 8, 10, 16, 32, 64. */
static int size_in(Str word, const char *const words[8]) {
    static const int sizes[8] = { 1, 2, 4, 8, 10, 16, 32, 64 };
    for (int i = 0; i < 8; i++) {
        if (str_equal(word, str_from_cstr(words[i]))) {
            return sizes[i];
        }
    }
    return 0;
}

int nasm_data_size(Str word) {
    static const char *const words[8] = { "db", "dw", "dd", "dq", "dt", "do", "dy", "dz" };
    return size_in(word, words);
}

int nasm_reserve_size(Str word) {
    static const char *const words[8] = { "resb", "resw", "resd", "resq", "rest", "reso", "resy",
                                          "resz" };
    return size_in(word, words);
}

int nasm_size_keyword(Str word) {
    static const char *const words[8] = { "byte", "word", "dword", "qword", "tword", "oword",
                                          "yword", "zword" };
    return size_in(word, words);
}
