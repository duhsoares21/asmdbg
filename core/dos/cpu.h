/*
 * dos/cpu.h — an 8086/80186 processor, with the 386 instructions of real mode.
 *
 * The instruction set is the whole 8086; the 80186 instructions NASM emits in `bits 16`
 * without a `cpu` directive (PUSH immediate, three-operand IMUL, shifts by an immediate,
 * PUSHA/POPA, ENTER/LEAVE, BOUND, INS/OUTS); and the 386 in real mode: 32-bit registers through
 * the 66h prefix, 32-bit addressing through 67h (with SIB), FS/GS, near Jcc, SETcc,
 * MOVZX/MOVSX, BT/BTS/BTR/BTC, BSF/BSR, SHLD/SHRD, two-operand IMUL, LSS/LFS/LGS,
 * PUSHAD/POPAD, PUSHFD/POPFD and CWDE/CDQ. Details follow a 386 in real mode: shift counts are
 * masked to 5 bits, PUSH SP pushes the old value, a divide error leaves CS:IP on the division
 * itself, and an offset above FFFFh is a general protection fault.
 *
 * Anything else (protected-mode and system instructions, the 486 and later, the x87) stops
 * execution with a fault that says what was missing, instead of carrying on with a wrong
 * result: a debugger that silently computes the wrong thing is worse than one that stops.
 *
 * The CPU knows nothing about DOS. It reads and writes the 1 MiB of memory it is given, and
 * everything else goes through a DosBus: interrupts (where the machine runs its BIOS and
 * DOS), I/O ports, and, when the debugger needs it, a look at every memory access.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

constexpr uint32_t DOS_MEMORY_SIZE = 0x100000;

/* General registers in encoding order. regs[] holds the full 32 bits (EAX...); the 16-bit
   and 8-bit registers are views of it. */
typedef enum : uint8_t {
    DOS_AX, DOS_CX, DOS_DX, DOS_BX, DOS_SP, DOS_BP, DOS_SI, DOS_DI,
} DosRegister;

/* Segment registers in encoding order. */
typedef enum : uint8_t {
    DOS_ES, DOS_CS, DOS_SS, DOS_DS, DOS_FS, DOS_GS,
} DosSegment;

/* What the machine did with an interrupt the CPU raised (INT n, a divide error...). */
typedef enum : uint8_t {
    DOS_INTERRUPT_DELIVER,  /* not handled: the CPU jumps through the interrupt vector table */
    DOS_INTERRUPT_HANDLED,  /* the machine ran it natively (its own BIOS or DOS function) */
    DOS_INTERRUPT_STOP,     /* the machine needs execution to stop (program exit, waiting for a
                               key); it keeps the reason itself */
} DosInterruptResult;

/*
 * The CPU's connection to the rest of the PC. dos/machine.c provides the real one; the
 * differential test tool provides its own. `context` is passed back to every function.
 * before_read and before_write may be nullptr: then memory is accessed with no call at all,
 * which is the normal case. When set, they are called once per byte, before the byte is
 * read or written, so the machine can record old values (history) or stop on a watchpoint.
 * Instruction fetches are not reported.
 */
typedef struct {
    void *context;
    DosInterruptResult (*interrupt)(void *context, uint8_t number);
    uint16_t (*port_in)(void *context, uint16_t port, bool is_word);
    void (*port_out)(void *context, uint16_t port, uint16_t value, bool is_word);
    void (*before_read)(void *context, uint32_t linear);
    void (*before_write)(void *context, uint32_t linear);
} DosBus;

typedef enum : uint8_t {
    DOS_FAULT_INVALID,      /* bytes that are not an instruction, or an invalid encoding */
    DOS_FAULT_UNSUPPORTED,  /* a real instruction this emulator does not run (x87, 486...) */
    DOS_FAULT_GP,           /* general protection: an offset beyond 64 KiB in real mode */
} DosFaultKind;

constexpr size_t DOS_FAULT_MESSAGE_CAPACITY = 256;

typedef struct {
    DosFaultKind kind;
    char message[DOS_FAULT_MESSAGE_CAPACITY];   /* shown to the user, in Portuguese */
} DosFault;

typedef enum : uint8_t {
    DOS_STEP_OK,
    DOS_STEP_FAULT,     /* cpu->fault says what happened; CS:IP is back on the instruction */
    DOS_STEP_STOPPED,   /* an interrupt handler of the bus returned DOS_INTERRUPT_STOP */
} DosStepResult;

typedef struct {
    uint8_t *memory;                /* DOS_MEMORY_SIZE bytes, owned by whoever made the CPU */
    DosBus bus;

    uint32_t regs[8];               /* EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI */
    uint16_t segments[6];           /* ES, CS, SS, DS, FS, GS */
    uint16_t ip;
    uint16_t flags;

    uint64_t instruction_count;     /* instructions completed */
    uint16_t start_cs;              /* where the current (or last) instruction began */
    uint16_t start_ip;
    uint8_t fetched;                /* bytes of the current (or last) instruction, prefixes
                                       included: where it ends, for the TimeFlow runs */
    uint8_t last_opcode;            /* opcode of the last instruction, prefixes skipped */
    bool used_32bit;                /* the program used 32-bit registers or FS/GS, so the
                                       debugger shows EAX... instead of AX... */
    DosFault fault;

    /* State of the instruction being executed. */
    bool stopped_by_bus;            /* the bus answered DOS_INTERRUPT_STOP */
    int8_t segment_override;        /* a DosSegment, or -1 */
    uint8_t repeat_prefix;          /* 0, F2h (REPNE) or F3h (REP/REPE) */
    bool operand_32;                /* 66h prefix */
    bool address_32;                /* 67h prefix */
    bool operand_is_register;       /* the ModR/M operand is ea_register, not memory */
    uint8_t ea_register;
    uint16_t ea_segment;            /* segment value (not index) of a memory operand */
    uint32_t ea_offset;
} DosCpu;

/* A CPU in the state of a reset: registers zero, FLAGS 0202h (interrupts enabled). */
void dos_cpu_init(DosCpu *cpu, uint8_t *memory, DosBus bus);

/* Executes one instruction at CS:IP. */
DosStepResult dos_cpu_step(DosCpu *cpu);

/* Raises interrupt `number` as INT n does: asks the bus first, and if it does not handle it,
   pushes FLAGS, CS and IP and jumps through the vector table. Returns false only if the bus
   asked to stop. */
[[nodiscard]] bool dos_cpu_interrupt(DosCpu *cpu, uint8_t number);

/* The fault kind as the protocol names it: "invalid", "unsupported", "gp". */
const char *dos_cpu_fault_kind_name(DosFaultKind kind);

/* The 20-bit address of segment:offset; only the low 16 bits of the offset count. */
static inline uint32_t dos_cpu_linear(uint16_t segment, uint32_t offset) {
    return (((uint32_t)segment << 4) + (offset & 0xFFFF)) & (DOS_MEMORY_SIZE - 1);
}

/* Memory access as instructions do it, with the bus told when it asked to be. A word that
   starts at offset FFFFh takes its second byte from offset 0 of the same segment. */
uint8_t dos_cpu_read8(DosCpu *cpu, uint16_t segment, uint32_t offset);
uint16_t dos_cpu_read16(DosCpu *cpu, uint16_t segment, uint32_t offset);
uint32_t dos_cpu_read32(DosCpu *cpu, uint16_t segment, uint32_t offset);
void dos_cpu_write8(DosCpu *cpu, uint16_t segment, uint32_t offset, uint8_t value);
void dos_cpu_write16(DosCpu *cpu, uint16_t segment, uint32_t offset, uint16_t value);
void dos_cpu_write32(DosCpu *cpu, uint16_t segment, uint32_t offset, uint32_t value);

void dos_cpu_push16(DosCpu *cpu, uint16_t value);
uint16_t dos_cpu_pop16(DosCpu *cpu);

static inline uint16_t dos_cpu_reg16(const DosCpu *cpu, DosRegister reg) {
    return (uint16_t)cpu->regs[reg];
}

/* Writing a 16-bit register keeps the high half of the 32-bit one, as on the 386. */
static inline void dos_cpu_set_reg16(DosCpu *cpu, DosRegister reg, uint16_t value) {
    cpu->regs[reg] = (cpu->regs[reg] & 0xFFFF0000u) | value;
}

/* 8-bit registers in encoding order: AL CL DL BL AH CH DH BH. */
static inline uint8_t dos_cpu_reg8(const DosCpu *cpu, int index) {
    return index < 4 ? (uint8_t)cpu->regs[index] : (uint8_t)(cpu->regs[index - 4] >> 8);
}

static inline void dos_cpu_set_reg8(DosCpu *cpu, int index, uint8_t value) {
    if (index < 4) {
        cpu->regs[index] = (cpu->regs[index] & 0xFFFFFF00u) | value;
    } else {
        cpu->regs[index - 4] = (cpu->regs[index - 4] & 0xFFFF00FFu) | ((uint32_t)value << 8);
    }
}
