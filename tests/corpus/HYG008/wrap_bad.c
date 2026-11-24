#define SYSV __attribute__((sysv_abi))
SYSV int Wrap_Used(int x) { return x + 1; }
SYSV int Wrap_Unused(int x) { return x - 1; }  // EXPECT: HYG008
static int helper(int x) { return x * 2; }
SYSV int Wrap_Twice(int x) { return helper(x); }
