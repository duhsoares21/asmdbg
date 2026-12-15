/*
 * dos/kernel.c — INT 21h.
 *
 * Calls report errors as DOS does: carry set and the error code in AX (2 file not found,
 * 3 path not found, 4 too many open files, 5 access denied, 6 invalid handle, 8 not enough
 * memory, 9 invalid memory block, 12 invalid access mode); carry clear on success. A
 * function the emulator does not have stops execution with a fault that names it.
 */
#include "dos/kernel.h"

#include <string.h>

#include "base/clock.h"
#include "dos/alu.h"
#include "dos/bios.h"
#include "dos/cp437.h"

enum { AL = 0, CL = 1, DL = 2, BL = 3, AH = 4, CH = 5, DH = 6, BH = 7 };

enum {
    DOS_ERROR_INVALID_FUNCTION = 1,
    DOS_ERROR_FILE_NOT_FOUND = 2,
    DOS_ERROR_PATH_NOT_FOUND = 3,
    DOS_ERROR_TOO_MANY_FILES = 4,
    DOS_ERROR_ACCESS_DENIED = 5,
    DOS_ERROR_INVALID_HANDLE = 6,
    DOS_ERROR_NO_MEMORY = 8,
    DOS_ERROR_INVALID_BLOCK = 9,
    DOS_ERROR_INVALID_ACCESS = 12,
};

constexpr int FIRST_FILE_HANDLE = 5;
constexpr int LAST_FILE_HANDLE = 254;

static uint16_t reg(const DosMachine *machine, DosRegister r) {
    return dos_cpu_reg16(&machine->cpu, r);
}

static void set_reg(DosMachine *machine, DosRegister r, uint16_t value) {
    dos_cpu_set_reg16(&machine->cpu, r, value);
}

static uint8_t reg8(const DosMachine *machine, int index) {
    return dos_cpu_reg8(&machine->cpu, index);
}

static void set_reg8(DosMachine *machine, int index, uint8_t value) {
    dos_cpu_set_reg8(&machine->cpu, index, value);
}

static void succeed(DosMachine *machine) {
    machine->cpu.flags &= (uint16_t)~DOS_FLAG_CF;
}

static void fail(DosMachine *machine, uint16_t code) {
    set_reg(machine, DOS_AX, code);
    machine->cpu.flags |= DOS_FLAG_CF;
}

static void set_zero(DosMachine *machine, bool zero) {
    if (zero) {
        machine->cpu.flags |= DOS_FLAG_ZF;
    } else {
        machine->cpu.flags &= (uint16_t)~DOS_FLAG_ZF;
    }
}

/* ------------------------------------------------------------------ console */

void dos_kernel_console_out(DosMachine *machine, uint8_t c) {
    if (c == 0x09) {
        int row;
        int column;
        dos_machine_cursor(machine, &row, &column);
        for (int i = 0; i < 8 - column % 8; i++) {
            dos_bios_tty(machine, 0x20, -1);
        }
        return;
    }
    dos_bios_tty(machine, c, -1);
}

/* A character from the keyboard: an extended key comes as 0, and its scan code on the
   next read. */
static bool read_char(DosMachine *machine, uint8_t *c) {
    if (machine->pending_scan >= 0) {
        *c = (uint8_t)machine->pending_scan;
        machine->pending_scan = -1;
        return true;
    }
    DosKey key;
    if (!dos_machine_take_key(machine, true, &key)) {
        return false;
    }
    if (key.ascii == 0) {
        machine->pending_scan = key.scan;
    }
    *c = key.ascii;
    return true;
}

static bool key_available(DosMachine *machine) {
    return dos_machine_has_key(machine) || machine->pending_scan >= 0;
}

/* A line typed with echo and backspace, up to `max_length` characters. The line typed so
   far lives in the machine, so a read cut short by a stop request resumes where it was.
   On return the line is in machine->line, machine->line_length long. */
static bool read_line(DosMachine *machine, int max_length, bool echo_line_feed) {
    if (!machine->line_active) {
        machine->line_active = true;
        machine->line_length = 0;
    }
    for (;;) {
        DosKey key;
        if (!dos_machine_take_key(machine, true, &key)) {
            return false;
        }
        if (key.ascii == 0x0D) {
            machine->line_active = false;
            dos_kernel_console_out(machine, 0x0D);
            if (echo_line_feed) {
                dos_kernel_console_out(machine, 0x0A);
            }
            return true;
        }
        if (key.ascii == 0x08) {
            if (machine->line_length > 0) {
                machine->line_length -= 1;
                dos_bios_tty(machine, 0x08, -1);
                dos_bios_tty(machine, 0x20, -1);
                dos_bios_tty(machine, 0x08, -1);
            }
        } else if (key.ascii == 0) {
            continue;               /* extended keys do not edit the line */
        } else if (machine->line_length < max_length) {
            machine->line[machine->line_length++] = key.ascii;
            dos_kernel_console_out(machine, key.ascii);
        } else {
            dos_machine_emit(machine, 0x07);    /* line full: beep */
        }
    }
}

/* AH=09h: the '$'-terminated string at DS:DX. */
static bool print_string(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    uint16_t segment = cpu->segments[DOS_DS];
    uint32_t offset = reg(machine, DOS_DX);
    for (uint32_t k = 0; k < 0x10000; k++) {
        uint8_t c = dos_cpu_read8(cpu, segment, offset + k);
        if (c == '$') {
            set_reg8(machine, AL, '$');
            return true;
        }
        dos_kernel_console_out(machine, c);
    }
    dos_machine_halt_fault(machine, "dos", true,
                           "INT 21h/09h: a string em DS:DX nao termina com '$' (64 KiB lidos)");
    return false;
}

/* AH=0Ah: a line into the buffer at DS:DX (byte 0 = its size, 1 = length read, 2... the
   characters and a CR). */
static bool buffered_input(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    uint16_t segment = cpu->segments[DOS_DS];
    uint32_t offset = reg(machine, DOS_DX);
    uint8_t size = dos_cpu_read8(cpu, segment, offset);
    if (size == 0) {
        return true;
    }
    if (!read_line(machine, size - 1, false)) {
        return false;
    }
    uint8_t length = machine->line_length;
    dos_cpu_write8(cpu, segment, offset + 1, length);
    for (uint32_t k = 0; k < length; k++) {
        dos_cpu_write8(cpu, segment, offset + 2 + k, machine->line[k]);
    }
    dos_cpu_write8(cpu, segment, offset + 2 + length, 0x0D);
    return true;
}

/* ------------------------------------------------------------------ program exit */

bool dos_kernel_check_psp_exit(DosMachine *machine, const char *what) {
    DosCpu *cpu = &machine->cpu;
    /* The CS of the INT instruction; reached through the stub, the caller's CS is in the
       interrupt frame on the stack. */
    uint16_t cs = machine->in_stub
                      ? dos_cpu_read16(cpu, cpu->segments[DOS_SS], reg(machine, DOS_SP) + 2u)
                      : cpu->start_cs;
    if (cs == DOS_PSP_SEGMENT) {
        return true;
    }
    dos_machine_halt_fault(machine, "dos", true,
                           "%s com CS = %04Xh, diferente do PSP (%04Xh): essa saida so funciona "
                           "num .COM (ou com CS apontando para o PSP). Num .EXE termine com "
                           "mov ax, 4C00h / int 21h", what, cs, DOS_PSP_SEGMENT);
    return false;
}

/* ------------------------------------------------------------------ files */

/* The '\0'-terminated name at segment:offset (at most 128 characters), with surrounding
   blanks removed. */
static Str read_file_name(DosMachine *machine, Arena *arena, uint16_t segment, uint16_t offset) {
    uint8_t name[128];
    int length = 0;
    while (length < 128) {
        uint8_t c = dos_cpu_read8(&machine->cpu, segment, (uint32_t)offset + (uint32_t)length);
        if (c == 0) {
            break;
        }
        name[length++] = c;
    }
    int begin = 0;
    while (begin < length && dos_cp437_is_space(name[begin])) {
        begin += 1;
    }
    while (length > begin && dos_cp437_is_space(name[length - 1])) {
        length -= 1;
    }

    StrBuilder utf8;
    str_builder_init(&utf8, arena);
    for (int i = begin; i < length; i++) {
        dos_cp437_append_utf8(&utf8, name[i]);
    }
    return str_builder_result(&utf8);
}

/* A DOS path as a host path: the drive letter is dropped, and the path, absolute or not, is
   taken inside the machine's folder. */
static Str host_path(const DosMachine *machine, Arena *arena, Str dos_path) {
    if (dos_path.length >= 2 && dos_path.data[1] == ':') {
        dos_path = str_slice(dos_path, 2, dos_path.length);
    }
    while (dos_path.length > 0 && (dos_path.data[0] == '\\' || dos_path.data[0] == '/')) {
        dos_path = str_slice(dos_path, 1, dos_path.length);
    }
    StrBuilder path;
    str_builder_init(&path, arena);
    str_builder_append(&path, machine->cwd);
    str_builder_append_char(&path, '\\');
    for (size_t i = 0; i < dos_path.length; i++) {
        str_builder_append_char(&path, dos_path.data[i] == '/' ? '\\' : dos_path.data[i]);
    }
    return str_builder_result(&path);
}

static Str file_name_argument(DosMachine *machine, Arena *arena) {
    Str name = read_file_name(machine, arena, machine->cpu.segments[DOS_DS], reg(machine, DOS_DX));
    return host_path(machine, arena, name);
}

static uint16_t error_for(FileProblem problem) {
    switch (problem) {
    case FILE_PROBLEM_NOT_FOUND:
        return DOS_ERROR_FILE_NOT_FOUND;
    case FILE_PROBLEM_PATH_NOT_FOUND:
        return DOS_ERROR_PATH_NOT_FOUND;
    default:
        return DOS_ERROR_ACCESS_DENIED;
    }
}

/* AH=3Ch (create) and 3Dh (open, AL bits 0-1: 0 read, 1 write, 2 both). */
static void open_file(DosMachine *machine, bool create) {
    uint8_t access = reg8(machine, AL) & 3;
    if (!create && access == 3) {
        fail(machine, DOS_ERROR_INVALID_ACCESS);
        return;
    }
    int handle = FIRST_FILE_HANDLE;
    while (handle <= LAST_FILE_HANDLE && machine->file_open[handle]) {
        handle += 1;
    }
    if (handle > LAST_FILE_HANDLE) {
        fail(machine, DOS_ERROR_TOO_MANY_FILES);
        return;
    }

    FileOpenMode mode = create ? FILE_OPEN_CREATE
                        : access == 0 ? FILE_OPEN_READ
                                      : FILE_OPEN_READ_WRITE;
    Arena scratch;
    arena_init(&scratch, 1024);
    FileProblem problem;
    bool opened = file_open(file_name_argument(machine, &scratch), mode, &machine->files[handle],
                            &problem);
    arena_free(&scratch);
    if (!opened) {
        fail(machine, error_for(problem));
        return;
    }
    machine->file_open[handle] = true;
    set_reg(machine, DOS_AX, (uint16_t)handle);
    succeed(machine);
}

static void close_file(DosMachine *machine) {
    uint16_t handle = reg(machine, DOS_BX);
    if (handle < DOS_MAX_FILES && machine->file_open[handle]) {
        file_close(machine->files[handle]);
        machine->file_open[handle] = false;
        succeed(machine);
    } else if (handle < FIRST_FILE_HANDLE) {
        succeed(machine);           /* closing a standard device does nothing */
    } else {
        fail(machine, DOS_ERROR_INVALID_HANDLE);
    }
}

static bool is_open(const DosMachine *machine, uint16_t handle) {
    return handle < DOS_MAX_FILES && machine->file_open[handle];
}

/* AH=3Fh: CX bytes from handle BX into DS:DX. Handle 0, unless redirected to a file, is
   the keyboard: a whole line is typed, then handed out as asked for. */
static bool read_handle(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    uint16_t handle = reg(machine, DOS_BX);
    uint16_t count = reg(machine, DOS_CX);
    uint16_t segment = cpu->segments[DOS_DS];
    uint32_t offset = reg(machine, DOS_DX);
    uint32_t total = 0;

    if (handle == 0 && !is_open(machine, 0)) {
        if (machine->stdin_length == 0) {
            if (!read_line(machine, 126, true)) {
                return false;
            }
            memcpy(machine->stdin_buffer, machine->line, machine->line_length);
            machine->stdin_buffer[machine->line_length] = 0x0D;
            machine->stdin_buffer[machine->line_length + 1] = 0x0A;
            machine->stdin_length = (uint8_t)(machine->line_length + 2);
        }
        total = count < machine->stdin_length ? count : machine->stdin_length;
        for (uint32_t k = 0; k < total; k++) {
            dos_cpu_write8(cpu, segment, offset + k, machine->stdin_buffer[k]);
        }
        machine->stdin_length -= (uint8_t)total;
        memmove(machine->stdin_buffer, machine->stdin_buffer + total, machine->stdin_length);
    } else {
        if (!is_open(machine, handle)) {
            fail(machine, DOS_ERROR_INVALID_HANDLE);
            return true;
        }
        while (total < count) {
            uint8_t chunk[4096];
            size_t wanted = count - total < sizeof chunk ? count - total : sizeof chunk;
            size_t got = 0;
            if (!file_read(machine->files[handle], chunk, wanted, &got)) {
                fail(machine, DOS_ERROR_ACCESS_DENIED);
                return true;
            }
            for (size_t k = 0; k < got; k++) {
                dos_cpu_write8(cpu, segment, offset + total + (uint32_t)k, chunk[k]);
            }
            total += (uint32_t)got;
            if (got < wanted) {
                break;              /* end of file */
            }
        }
    }
    set_reg(machine, DOS_AX, (uint16_t)total);
    succeed(machine);
    return true;
}

/* AH=40h: CX bytes from DS:DX to handle BX. Writing 0 bytes to a file cuts it at the
   current position. As on DOS the bytes are read before the handle is checked. */
static void write_handle(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    uint16_t handle = reg(machine, DOS_BX);
    uint16_t count = reg(machine, DOS_CX);
    uint16_t segment = cpu->segments[DOS_DS];
    uint32_t offset = reg(machine, DOS_DX);

    if (!is_open(machine, handle)) {
        for (uint32_t k = 0; k < count; k++) {
            uint8_t c = dos_cpu_read8(cpu, segment, offset + k);
            if (handle == 1 || handle == 2) {
                dos_kernel_console_out(machine, c);
            }
        }
        if (handle >= 1 && handle <= 4) {       /* the screen; AUX and PRN swallow it */
            set_reg(machine, DOS_AX, count);
            succeed(machine);
        } else {
            fail(machine, DOS_ERROR_INVALID_HANDLE);
        }
        return;
    }

    FileHandle file = machine->files[handle];
    if (count == 0 && !file_truncate(file)) {
        fail(machine, DOS_ERROR_ACCESS_DENIED);
        return;
    }
    for (uint32_t done = 0; done < count;) {
        uint8_t chunk[4096];
        uint32_t size = count - done < sizeof chunk ? count - done : (uint32_t)sizeof chunk;
        for (uint32_t k = 0; k < size; k++) {
            chunk[k] = dos_cpu_read8(cpu, segment, offset + done + k);
        }
        if (!file_write(file, chunk, size)) {
            fail(machine, DOS_ERROR_ACCESS_DENIED);
            return;
        }
        done += size;
    }
    set_reg(machine, DOS_AX, count);
    succeed(machine);
}

/* AH=42h: moves handle BX's position by CX:DX from the start (AL=0), the current position
   (1) or the end (2); the new position comes back in DX:AX. */
static void seek_handle(DosMachine *machine) {
    uint16_t handle = reg(machine, DOS_BX);
    if (!is_open(machine, handle)) {
        fail(machine, DOS_ERROR_INVALID_HANDLE);
        return;
    }
    uint8_t origin = reg8(machine, AL);
    int64_t distance = (int64_t)((uint32_t)reg(machine, DOS_CX) << 16 | reg(machine, DOS_DX));
    if (origin != 0 && (distance & 0x80000000)) {
        distance -= (int64_t)1 << 32;       /* relative moves are signed */
    }
    FileSeekOrigin from = origin == 1   ? FILE_SEEK_FROM_CURRENT
                          : origin == 2 ? FILE_SEEK_FROM_END
                                        : FILE_SEEK_FROM_START;
    uint64_t position;
    if (!file_seek(machine->files[handle], distance, from, &position)) {
        fail(machine, DOS_ERROR_INVALID_FUNCTION);
        return;
    }
    set_reg(machine, DOS_DX, (uint16_t)(position >> 16));
    set_reg(machine, DOS_AX, (uint16_t)position);
    succeed(machine);
}

static void delete_file(DosMachine *machine) {
    Arena scratch;
    arena_init(&scratch, 1024);
    FileProblem problem;
    bool deleted = file_delete(file_name_argument(machine, &scratch), &problem);
    arena_free(&scratch);
    if (deleted) {
        succeed(machine);
    } else {
        fail(machine, problem == FILE_PROBLEM_DENIED ? DOS_ERROR_ACCESS_DENIED
                                                     : DOS_ERROR_FILE_NOT_FOUND);
    }
}

bool dos_kernel_file_position(const DosMachine *machine, int handle, uint64_t *position) {
    return machine->file_open[handle]
           && file_seek(machine->files[handle], 0, FILE_SEEK_FROM_CURRENT, position);
}

void dos_kernel_set_file_position(DosMachine *machine, int handle, uint64_t position) {
    if (machine->file_open[handle]) {
        /* Seeking to a non-negative position cannot fail, even past the end of the file. */
        uint64_t new_position;
        [[maybe_unused]] bool moved = file_seek(machine->files[handle], (int64_t)position,
                                                FILE_SEEK_FROM_START, &new_position);
    }
}

void dos_kernel_close_files(DosMachine *machine) {
    for (int handle = 0; handle < DOS_MAX_FILES; handle++) {
        if (machine->file_open[handle]) {
            file_close(machine->files[handle]);
            machine->file_open[handle] = false;
        }
    }
}

/* ------------------------------------------------------------------ memory blocks */
/*
 * Each block has a one-paragraph control block (MCB) before it, so a block at segment S of
 * P paragraphs occupies S-1 up to S+P. At load the program owns everything from its PSP to
 * the top of memory, as on DOS; it must shrink that block (4Ah) before allocating.
 */

static int find_block(const DosMachine *machine, uint16_t segment) {
    for (int i = 0; i < machine->block_count; i++) {
        if (machine->blocks[i].segment == segment) {
            return i;
        }
    }
    return -1;
}

/* AH=48h: BX paragraphs, first fit; on failure BX = the largest free block. */
static void allocate_block(DosMachine *machine) {
    uint16_t wanted = reg(machine, DOS_BX);

    /* The blocks sorted by position, to walk the gaps between them. */
    DosMemoryBlock sorted[DOS_MAX_BLOCKS];
    int count = machine->block_count;
    memcpy(sorted, machine->blocks, (size_t)count * sizeof sorted[0]);
    for (int i = 1; i < count; i++) {
        for (int j = i; j > 0 && sorted[j].segment < sorted[j - 1].segment; j--) {
            DosMemoryBlock swap = sorted[j];
            sorted[j] = sorted[j - 1];
            sorted[j - 1] = swap;
        }
    }

    int largest = 0;
    int cursor = DOS_PSP_SEGMENT - 1;
    for (int i = 0; i <= count; i++) {
        int gap_end = i < count ? sorted[i].segment - 1 : DOS_MEMORY_TOP;
        if (gap_end > cursor) {
            int available = gap_end - cursor - 1;
            if (available >= wanted && count < DOS_MAX_BLOCKS) {
                uint16_t segment = (uint16_t)(cursor + 1);
                machine->blocks[machine->block_count++] = (DosMemoryBlock){ segment, wanted };
                set_reg(machine, DOS_AX, segment);
                succeed(machine);
                return;
            }
            largest = available > largest ? available : largest;
        }
        if (i < count) {
            int block_end = sorted[i].segment + sorted[i].paragraphs;
            cursor = block_end > cursor ? block_end : cursor;
        }
    }
    set_reg(machine, DOS_BX, (uint16_t)largest);
    fail(machine, DOS_ERROR_NO_MEMORY);
}

static void free_block(DosMachine *machine) {
    int index = find_block(machine, machine->cpu.segments[DOS_ES]);
    if (index < 0) {
        fail(machine, DOS_ERROR_INVALID_BLOCK);
        return;
    }
    machine->blocks[index] = machine->blocks[--machine->block_count];
    succeed(machine);
}

/* AH=4Ah: block ES becomes BX paragraphs, if the next block leaves room; on failure BX =
   the most it can have. */
static void resize_block(DosMachine *machine) {
    uint16_t segment = machine->cpu.segments[DOS_ES];
    int index = find_block(machine, segment);
    if (index < 0) {
        fail(machine, DOS_ERROR_INVALID_BLOCK);
        return;
    }
    int next = DOS_MEMORY_TOP;
    for (int i = 0; i < machine->block_count; i++) {
        int other = machine->blocks[i].segment;
        if (other > segment && other - 1 < next) {
            next = other - 1;
        }
    }
    int available = next - segment;
    uint16_t wanted = reg(machine, DOS_BX);
    if (wanted > available) {
        set_reg(machine, DOS_BX, (uint16_t)available);
        fail(machine, DOS_ERROR_NO_MEMORY);
        return;
    }
    machine->blocks[index].paragraphs = wanted;
    succeed(machine);
}

/* ------------------------------------------------------------------ INT 21h */

const char *dos_kernel_irreversible_effect(const DosMachine *machine) {
    switch (reg8(machine, AH)) {
    case 0x39: return "criar pasta";
    case 0x3A: return "remover pasta";
    case 0x3B: return "mudar de pasta";
    case 0x3C: return "criar arquivo";
    case 0x3D: return "abrir arquivo";
    case 0x3E: return "fechar arquivo";
    case 0x41: return "apagar arquivo";
    case 0x56: return "renomear arquivo";
    case 0x5A: return "criar arquivo temporario";
    case 0x5B: return "criar arquivo novo";
    case 0x40: return is_open(machine, reg(machine, DOS_BX)) ? "escrever em arquivo" : nullptr;
    default: return nullptr;
    }
}

/* AH=0Ch: empties the keyboard buffer (unless a line is being typed), then runs input
   function AL. */
static bool flush_and_read(DosMachine *machine) {
    if (!machine->line_active) {
        dos_machine_flush_keys(machine);
        machine->pending_scan = -1;
    }
    uint8_t function = reg8(machine, AL);
    bool is_input = function == 0x01 || function == 0x06 || function == 0x07 || function == 0x08
                    || function == 0x0A;
    if (is_input) {
        set_reg(machine, DOS_AX, (uint16_t)(function << 8 | function));
        if (!dos_kernel_int21(machine)) {
            return false;
        }
        set_reg(machine, DOS_AX, (uint16_t)(0x0C << 8 | reg8(machine, AL)));
    }
    return true;
}

bool dos_kernel_int21(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    uint8_t function = reg8(machine, AH);
    uint8_t c;
    ClockTime now;
    switch (function) {
    case 0x00:
        if (!dos_kernel_check_psp_exit(machine, "INT 21h/00h")) {
            return false;
        }
        dos_machine_halt_exit(machine, 0, "");
        return false;
    case 0x4C:
        dos_machine_halt_exit(machine, reg8(machine, AL), "");
        return false;
    case 0x31:
        dos_machine_halt_exit(machine, reg8(machine, AL),
                              "o programa terminou como residente (INT 21h/31h, TSR)");
        return false;
    case 0x01:                      /* read a character, with echo */
        if (!read_char(machine, &c)) {
            return false;
        }
        if (c != 0) {
            dos_kernel_console_out(machine, c);
        }
        set_reg8(machine, AL, c);
        break;
    case 0x02:                      /* write DL */
        c = reg8(machine, DL);
        dos_kernel_console_out(machine, c);
        set_reg8(machine, AL, c);
        break;
    case 0x06:                      /* direct console: DL=FFh reads without waiting */
        c = reg8(machine, DL);
        if (c != 0xFF) {
            dos_kernel_console_out(machine, c);
            set_reg8(machine, AL, c);
        } else if (key_available(machine)) {
            if (!read_char(machine, &c)) {
                return false;
            }
            set_reg8(machine, AL, c);
            set_zero(machine, false);
        } else {
            set_reg8(machine, AL, 0);
            set_zero(machine, true);
        }
        break;
    case 0x07:
    case 0x08:                      /* read a character, without echo */
        if (!read_char(machine, &c)) {
            return false;
        }
        set_reg8(machine, AL, c);
        break;
    case 0x09:
        return print_string(machine);
    case 0x0A:
        return buffered_input(machine);
    case 0x0B:                      /* is a key waiting? */
        set_reg8(machine, AL, key_available(machine) ? 0xFF : 0);
        break;
    case 0x0C:
        return flush_and_read(machine);
    case 0x0E:                      /* select drive: 26 drives */
        set_reg8(machine, AL, 26);
        break;
    case 0x19:                      /* current drive: C: */
        set_reg8(machine, AL, 2);
        break;
    case 0x1A:
        machine->dta_segment = cpu->segments[DOS_DS];
        machine->dta_offset = reg(machine, DOS_DX);
        break;
    case 0x25:                      /* set interrupt vector AL to DS:DX */
        dos_cpu_write16(cpu, 0, reg8(machine, AL) * 4u, reg(machine, DOS_DX));
        dos_cpu_write16(cpu, 0, reg8(machine, AL) * 4u + 2, cpu->segments[DOS_DS]);
        break;
    case 0x2A:                      /* date; AL = day of the week, 0 = Sunday */
        now = clock_local_time();
        set_reg(machine, DOS_CX, (uint16_t)now.year);
        set_reg(machine, DOS_DX, (uint16_t)(now.month << 8 | now.day));
        set_reg8(machine, AL, (uint8_t)now.weekday);
        break;
    case 0x2C:                      /* time; DL = hundredths */
        now = clock_local_time();
        set_reg(machine, DOS_CX, (uint16_t)(now.hour << 8 | now.minute));
        set_reg(machine, DOS_DX, (uint16_t)(now.second << 8 | now.millisecond / 10));
        break;
    case 0x2F:
        cpu->segments[DOS_ES] = machine->dta_segment;
        set_reg(machine, DOS_BX, machine->dta_offset);
        break;
    case 0x30:                      /* version: DOS 5.0 */
        set_reg(machine, DOS_AX, 0x0005);
        set_reg(machine, DOS_BX, 0);
        set_reg(machine, DOS_CX, 0);
        break;
    case 0x33:                      /* Ctrl-Break checking: off */
        if (reg8(machine, AL) == 0) {
            set_reg8(machine, DL, 0);
        }
        break;
    case 0x35:                      /* get interrupt vector AL into ES:BX */
        set_reg(machine, DOS_BX, dos_cpu_read16(cpu, 0, reg8(machine, AL) * 4u));
        cpu->segments[DOS_ES] = dos_cpu_read16(cpu, 0, reg8(machine, AL) * 4u + 2);
        break;
    case 0x3C:
    case 0x3D:
        open_file(machine, function == 0x3C);
        break;
    case 0x3E:
        close_file(machine);
        break;
    case 0x3F:
        return read_handle(machine);
    case 0x40:
        write_handle(machine);
        break;
    case 0x41:
        delete_file(machine);
        break;
    case 0x42:
        seek_handle(machine);
        break;
    case 0x44:                      /* IOCTL: only "get device information" */
        if (reg8(machine, AL) == 0x00) {
            set_reg(machine, DOS_DX, reg(machine, DOS_BX) < 3 ? 0x80D3 : 0x0002);
            succeed(machine);
        } else {
            fail(machine, DOS_ERROR_INVALID_FUNCTION);
        }
        break;
    case 0x47:                      /* current folder: the root */
        dos_cpu_write8(cpu, cpu->segments[DOS_DS], reg(machine, DOS_SI), 0);
        succeed(machine);
        break;
    case 0x48:
        allocate_block(machine);
        break;
    case 0x49:
        free_block(machine);
        break;
    case 0x4A:
        resize_block(machine);
        break;
    case 0x51:
    case 0x62:                      /* the PSP segment */
        set_reg(machine, DOS_BX, DOS_PSP_SEGMENT);
        break;
    default:
        dos_machine_halt_fault(machine, "dos", true,
                               "INT 21h funcao %02Xh nao suportada pelo emulador", function);
        return false;
    }
    return true;
}
