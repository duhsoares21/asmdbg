using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>E2: leitor das saidas reais do build (gravadas do nasm 3.02, gcc 16 e ld 2.47 do WinLibs no
/// Windows e do Arch no WSL), com {ROOT}/{WROOT} no lugar da pasta do projeto.</summary>
internal static partial class Program
{
    private const string WinOut1 = """
[0/2] Re-checking globbed directories...
[1/4] Building ASM_NASM object CMakeFiles/errs.dir/src/errs.asm.obj
FAILED: [code=1] CMakeFiles/errs.dir/src/errs.asm.obj 
C:\Users\edusc\AppData\Local\asmdbg\toolchain\nasm-3.02\nasm.exe   -f win64 -I{ROOT}/includes/ -DWIN32 -MD CMakeFiles\errs.dir\src\errs.asm.obj.d -MT CMakeFiles/errs.dir/src/errs.asm.obj -o CMakeFiles/errs.dir/src/errs.asm.obj {ROOT}/src/errs.asm
{ROOT}/src/errs.asm:17: error: instruction expected, found `movx eax'
[2/4] Building C object CMakeFiles/errs.dir/src/main.c.obj
FAILED: [code=1] CMakeFiles/errs.dir/src/main.c.obj 
C:\Users\edusc\AppData\Local\asmdbg\toolchain\mingw-16.2.0-r3\bin\gcc.exe   -g -MD -MT CMakeFiles/errs.dir/src/main.c.obj -MF CMakeFiles\errs.dir\src\main.c.obj.d -o CMakeFiles/errs.dir/src/main.c.obj -c {ROOT}/src/main.c
{ROOT}/src/main.c: In function 'main':
{ROOT}/src/main.c:7:13: error: initialization of 'int' from 'char *' makes integer from pointer without a cast [-Wint-conversion]
    7 |     int x = "texto";
      |             ^~~~~~~
{ROOT}/src/main.c:8:25: error: 'y' undeclared (first use in this function)
    8 |     return asm_main() + y + falta_ld(1);
      |                         ^
{ROOT}/src/main.c:8:25: note: each undeclared identifier is reported only once for each function it appears in
ninja: build stopped: subcommand failed.
""";
    private const string WinOut2 = """
[0/2] Re-checking globbed directories...
[1/4] Building ASM_NASM object CMakeFiles/errs.dir/src/errs.asm.obj
{ROOT}/src/errs.asm:18: warning: byte exceeds bounds [-w+number-overflow]
[2/4] Building C object CMakeFiles/errs.dir/src/main.c.obj
{ROOT}/src/main.c: In function 'main':
{ROOT}/src/main.c:7:14: warning: overflow in conversion from 'int' to 'char' changes value from '300' to '44' [-Woverflow]
    7 |     char c = 300;
      |              ^~~
[3/4] Linking C executable errs.exe
FAILED: [code=1] errs.exe 
C:\WINDOWS\system32\cmd.exe /C "cd . && C:\Users\edusc\AppData\Local\asmdbg\toolchain\mingw-16.2.0-r3\bin\gcc.exe -g  CMakeFiles/errs.dir/src/errs.asm.obj CMakeFiles/errs.dir/src/main.c.obj -o errs.exe -Wl,--out-implib,liberrs.dll.a -Wl,--major-image-version,0,--minor-image-version,0  -lkernel32 -luser32 -lgdi32 -lwinspool -lshell32 -lole32 -loleaut32 -luuid -lcomdlg32 -ladvapi32 && cd ."
C:/Users/edusc/AppData/Local/asmdbg/toolchain/mingw-16.2.0-r3/bin/../lib/gcc/x86_64-w64-mingw32/16.2.0/../../../../x86_64-w64-mingw32/bin/ld.exe: CMakeFiles/errs.dir/src/errs.asm.obj:C:/Users/edusc/App:(.text+0x13): undefined reference to `falta_asm'
C:/Users/edusc/AppData/Local/asmdbg/toolchain/mingw-16.2.0-r3/bin/../lib/gcc/x86_64-w64-mingw32/16.2.0/../../../../x86_64-w64-mingw32/bin/ld.exe: CMakeFiles/errs.dir/src/main.c.obj: in function `main':
{ROOT}/src/main.c:8:(.text+0x26): undefined reference to `falta_ld'
collect2.exe: error: ld returned 1 exit status
ninja: build stopped: subcommand failed.
""";
    private const string WinOut3 = """
{ROOT}/src/errs.asm:18: warning: byte exceeds bounds [-w+number-overflow]
{ROOT}/src/errs.asm:19: error: symbol `nao_existe' not defined
""";
    private const string LinuxOut = """
[0/2] Re-checking globbed directories...
[1/4] Building ASM_NASM object CMakeFiles/errs.dir/src/errs.asm.o
{WROOT}/src/errs.asm:18: warning: byte exceeds bounds [-w+number-overflow]
[2/4] Building C object CMakeFiles/errs.dir/src/main.c.o
{WROOT}/src/main.c: In function 'main':
{WROOT}/src/main.c:7:14: warning: overflow in conversion from 'int' to 'char' changes value from '300' to '44' [-Woverflow]
    7 |     char c = 300;
      |              ^~~
[3/4] Linking C executable errs
FAILED: [code=1] errs 
: && /usr/sbin/cc  -Wl,-z,noexecstack -Wl,--dependency-file=CMakeFiles/errs.dir/link.d CMakeFiles/errs.dir/src/errs.asm.o CMakeFiles/errs.dir/src/main.c.o -o errs   && :
/usr/bin/ld: CMakeFiles/errs.dir/src/errs.asm.o: warning: relocation against `falta_asm' in read-only section `.text'
/usr/bin/ld: CMakeFiles/errs.dir/src/errs.asm.o: in function `asm_main':
{WROOT}/src/errs.asm:17:(.text+0x13): undefined reference to `falta_asm'
/usr/bin/ld: CMakeFiles/errs.dir/src/main.c.o: in function `main':
main.c:(.text+0x1f): undefined reference to `falta_ld'
/usr/bin/ld: warning: creating DT_TEXTREL in a PIE
collect2: error: ld returned 1 exit status
ninja: build stopped: subcommand failed.
""";
    private const string AsmText = """
%include "platform.inc"

global asm_main

section .data
msg: db "Ola do asm!", 0

section .text

; asm_main: chamada pelo main.c (ABI da plataforma)
asm_main:
    sub rsp, SHADOW + 8             ; shadow space (Win64) + alinhamento de 16 no call
    lea ARG1, [rel msg]
    call EXTCALL(puts)
    xor eax, eax
    extern falta_asm
    call falta_asm
    mov al, 300
    add rsp, SHADOW + 8
    ret
""";
    private const string MainText = """
/* main em C */
extern int asm_main(void);
extern int falta_ld(int);

int main(void)
{
    char c = 300;
    return asm_main() + c + falta_ld(1);
}
""";

    private static (string Root, string Build) ErrsProject()
    {
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg-e2-{Environment.ProcessId}", "errs");
        Directory.CreateDirectory(Path.Combine(root, "src"));
        Directory.CreateDirectory(Path.Combine(root, "cmake-build-debug"));
        File.WriteAllText(Path.Combine(root, "src", "errs.asm"), AsmText);
        File.WriteAllText(Path.Combine(root, "src", "main.c"), MainText);
        return (root, Path.Combine(root, "cmake-build-debug"));
    }

    private static List<BuildDiag> ParseOut(string text, string root, string build)
    {
        string fwd = root.Replace('\\', '/');
        string wsl = "/mnt/" + char.ToLowerInvariant(fwd[0]) + fwd[2..];
        return BuildDiagnostics.Parse(text.Replace("{ROOT}", fwd).Replace("{WROOT}", wsl).Split('\n'), root, build);
    }

    private static string Show(BuildDiag d, string root) =>
        $"{d.Severity}|{(d.File == null ? "-" : Path.GetRelativePath(root, d.File).Replace('\\', '/'))}|{d.Line}|{d.Col}|{d.Message}";

    private static void Expect(List<BuildDiag> got, string root, params string[] want)
    {
        var lines = got.Select(d => Show(d, root)).ToList();
        if (!lines.SequenceEqual(want)) throw new Exception("diagnosticos:\n  " + string.Join("\n  ", lines));
    }

    private static void TestBuildDiagnosticsNasmGccWindows()
    {
        var (root, build) = ErrsProject();
        var d = ParseOut(WinOut1, root, build);
        Expect(d, root,
            "error|src/errs.asm|17|0|instruction expected, found `movx eax'",
            "error|src/main.c|7|13|initialization of 'int' from 'char *' makes integer from pointer without a cast [-Wint-conversion]",
            "error|src/main.c|8|25|'y' undeclared (first use in this function)");
        if (d[2].Notes.Count != 1 || !d[2].Notes[0].StartsWith("each undeclared")) throw new Exception("nota do gcc");
        Expect(ParseOut(WinOut3, root, build), root,
            "warning|src/errs.asm|18|0|byte exceeds bounds [-w+number-overflow]",
            "error|src/errs.asm|19|0|symbol `nao_existe' not defined");
    }

    private static void TestBuildDiagnosticsForgetSavedFile()
    {
        // arquivo salvo: os erros dele (texto antigo) saem; os dos outros ficam ate o proximo build
        var (root, build) = ErrsProject();
        var d = ParseOut(WinOut1, root, build);
        string asm = Path.Combine(root, "src", "errs.asm"), c = Path.Combine(root, "src", "main.c");
        var rest = BuildDiagnostics.WithoutFile(d, asm.Replace('\\', '/'));
        Expect(rest, root,
            "error|src/main.c|7|13|initialization of 'int' from 'char *' makes integer from pointer without a cast [-Wint-conversion]",
            "error|src/main.c|8|25|'y' undeclared (first use in this function)");
        if (BuildDiagnostics.WithoutFile(d, Path.Combine(root, "outro.asm")).Count != d.Count) throw new Exception("arquivo sem erro nao muda a lista");
        // sem nenhum com arquivo, o geral do ld (que so acompanhava) sai junto
        var link = new List<BuildDiag> { rest[0], new("error", null, 0, 0, "ld returned 1 exit status", "collect2.exe: error: ld returned 1 exit status") };
        if (BuildDiagnostics.WithoutFile(link, c).Count != 0) throw new Exception("geral do ld devia sair junto");
        var general = new List<BuildDiag> { new("error", null, 0, 0, "configure falhou", "x") };
        if (BuildDiagnostics.WithoutFile(general, c).Count != 1) throw new Exception("geral sozinho nao e do arquivo salvo");
    }

    private static void TestBuildDiagnosticsLdWindows()
    {
        var (root, build) = ErrsProject();
        var d = ParseOut(WinOut2, root, build);
        Expect(d, root,
            "warning|src/errs.asm|18|0|byte exceeds bounds [-w+number-overflow]",
            "warning|src/main.c|7|14|overflow in conversion from 'int' to 'char' changes value from '300' to '44' [-Woverflow]",
            "error|src/errs.asm|0|0|undefined reference to `falta_asm'",
            "error|src/main.c|8|0|undefined reference to `falta_ld'",
            "error|-|0|0|ld returned 1 exit status");
        if (d[2].Symbol != "falta_asm" || BuildDiagnostics.SymbolLine(AsmText, "falta_asm") != 17) throw new Exception("linha pelo simbolo (asm)");
        if (BuildDiagnostics.SymbolLine(MainText, "falta_ld") != 8) throw new Exception("linha pelo simbolo (C, pula o extern)");
    }

    private static void TestBuildDiagnosticsLinuxElf64()
    {
        var (root, build) = ErrsProject();
        Expect(ParseOut(LinuxOut, root, build), root,
            "warning|src/errs.asm|18|0|byte exceeds bounds [-w+number-overflow]",
            "warning|src/main.c|7|14|overflow in conversion from 'int' to 'char' changes value from '300' to '44' [-Woverflow]",
            "warning|src/errs.asm|0|0|relocation against `falta_asm' in read-only section `.text'",
            "error|src/errs.asm|17|0|undefined reference to `falta_asm'",
            "error|src/main.c|0|0|undefined reference to `falta_ld'",
            "warning|-|0|0|creating DT_TEXTREL in a PIE",
            "error|-|0|0|ld returned 1 exit status");
    }

    private static void TestBuildDiagnosticsIgnoresNoise()
    {
        var d = BuildDiagnostics.Parse([
            "[build] [1/3] Building C object CMakeFiles/x.dir/main.c.obj",
            @"C:\tc\nasm.exe -f win64 -IC:/p/includes/ -o CMakeFiles/x.dir/a.asm.obj C:/p/a.asm",
            "ninja: build stopped: subcommand failed.",
            "    7 |     char c = 300;",
            "-- Configuring done (1.2s)",
            "CMake Error at CMakeLists.txt:3 (project):",
        ], null, null);
        if (d.Count != 0) throw new Exception("ruido virou diagnostico: " + string.Join(" / ", d.Select(x => x.Raw)));
        var rel = BuildDiagnostics.Parse(["[build] src/a.asm:3: error: x"], @"C:\proj", @"C:\proj\cmake-build-debug");
        if (rel.Count != 1 || rel[0].File != Path.GetFullPath(@"C:\proj\src\a.asm")) throw new Exception("relativo: " + rel.FirstOrDefault()?.File);
    }
}
