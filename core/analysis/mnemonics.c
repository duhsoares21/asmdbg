/*
 * analysis/mnemonics.c — the lists behind the instruction classes.
 */
#include "analysis/mnemonics.h"

static const char *const CONDITIONAL_JUMPS[] = {
    "jo", "jno", "jb", "jc", "jnae", "jae", "jnb", "jnc", "je", "jz", "jne", "jnz", "jbe", "jna",
    "ja", "jnbe", "js", "jns", "jp", "jpe", "jnp", "jpo", "jl", "jnge", "jge", "jnl", "jle",
    "jng", "jg", "jnle", "jcxz", "jecxz", "jrcxz", "loop", "loope", "loopne", "loopz", "loopnz",
    "xbegin", nullptr,
};

static const char *const RETURNS[] = {
    "ret", "retn", "retq", "retf", "iret", "iretd", "iretq", "sysret", "sysexit", nullptr,
};

static const char *const STOPS[] = { "ud2", "ud0", "ud1", "hlt", nullptr };

bool mnemonic_in(Str mnemonic, const char *const *list) {
    for (; *list != nullptr; list++) {
        if (str_equal(mnemonic, str_from_cstr(*list))) {
            return true;
        }
    }
    return false;
}

bool mnemonic_is_conditional_jump(Str mnemonic) {
    return mnemonic_in(mnemonic, CONDITIONAL_JUMPS);
}

bool mnemonic_is_return(Str mnemonic) {
    return mnemonic_in(mnemonic, RETURNS);
}

bool mnemonic_is_stop(Str mnemonic) {
    return mnemonic_in(mnemonic, STOPS);
}

bool mnemonic_falls_through(Str mnemonic) {
    return !mnemonic_is_return(mnemonic) && !mnemonic_is_stop(mnemonic)
           && !str_equal(mnemonic, STR_LIT("jmp"));
}
