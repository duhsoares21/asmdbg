#define SYSV __attribute__((sysv_abi))
SYSV int Wrap_Used(int x) { return x + 1; }
static int helper(int x) { return x * 2; }
SYSV int Wrap_Twice(int x) { return helper(x); }
