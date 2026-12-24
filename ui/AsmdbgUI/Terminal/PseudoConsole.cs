using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace AsmdbgUI;

/// <summary>Um processo num console sem janela (ConPTY): o que ele escreve sai em <see cref="Output"/> como texto UTF-8
/// com sequencias VT, e o que for escrito em <see cref="Input"/> chega a ele como teclado.</summary>
internal sealed class PseudoConsole : IDisposable
{
    private readonly object _gate = new();
    private readonly SafeProcessHandle _process;
    private IntPtr _console;

    /// <summary>Tem de ser lido sem parar por outra thread, ate o fim: sem leitura o programa trava e o
    /// <see cref="CloseConsole"/> pode nao voltar.</summary>
    public FileStream Output { get; }
    public FileStream Input { get; }
    public int ProcessId { get; }

    private PseudoConsole(IntPtr console, SafeProcessHandle process, int processId, FileStream output, FileStream input)
    {
        _console = console;
        _process = process;
        ProcessId = processId;
        Output = output;
        Input = input;
    }

    /// <summary>Abre o console e o programa. Lanca <see cref="Win32Exception"/> se o programa nao abre.</summary>
    public static PseudoConsole Start(string commandLine, string folder, int columns, int rows)
    {
        SafeFileHandle? inputRead = null, inputWrite = null, outputRead = null, outputWrite = null;
        IntPtr console = IntPtr.Zero, attributes = IntPtr.Zero;
        bool attributesReady = false, started = false;
        try
        {
            if (!CreatePipe(out inputRead, out inputWrite, IntPtr.Zero, 0)) throw new Win32Exception();
            if (!CreatePipe(out outputRead, out outputWrite, IntPtr.Zero, 0)) throw new Win32Exception();
            int result = CreatePseudoConsole(SizeOf(columns, rows), inputRead, outputWrite, 0, out console);
            if (result != 0) throw new Win32Exception(result);

            nint size = 0;
            InitializeProcThreadAttributeList(IntPtr.Zero, 1, 0, ref size);
            attributes = Marshal.AllocHGlobal(size);
            if (!InitializeProcThreadAttributeList(attributes, 1, 0, ref size)) throw new Win32Exception();
            attributesReady = true;
            if (!UpdateProcThreadAttribute(attributes, 0, AttributePseudoConsole, console, IntPtr.Size, IntPtr.Zero, IntPtr.Zero))
                throw new Win32Exception();

            var startup = new StartupInfoEx { AttributeList = attributes };
            startup.Info.Size = Marshal.SizeOf<StartupInfoEx>();
            // com os handles zerados o programa usa o console novo; sem isto ele herdaria a saida do asmdbg quando ela
            // esta redirecionada, e nada apareceria no terminal
            startup.Info.Flags = UseStdHandles;
            // "ignorar Ctrl+C" passa de pai para filho: se quem abriu o asmdbg o ligou, o Ctrl+C nao pararia nada aqui
            SetConsoleCtrlHandler(IntPtr.Zero, false);
            // o CreateProcessW escreve na linha de comando: tem de ser um buffer, nao uma string
            char[] command = (commandLine + "\0").ToCharArray();
            if (!CreateProcess(null, command, IntPtr.Zero, IntPtr.Zero, false, ExtendedStartupInfo, IntPtr.Zero, folder,
                    ref startup, out var info))
                throw new Win32Exception();
            CloseHandle(info.Thread);
            started = true;
            return new PseudoConsole(console, new SafeProcessHandle(info.Process, true), info.ProcessId,
                new FileStream(outputRead, FileAccess.Read, 1), new FileStream(inputWrite, FileAccess.Write, 1));
        }
        finally
        {
            if (attributesReady) DeleteProcThreadAttributeList(attributes);
            if (attributes != IntPtr.Zero) Marshal.FreeHGlobal(attributes);
            // as pontas do console sao dele (o ConPTY as duplicou); as nossas so ficam se tudo deu certo
            inputRead?.Dispose();
            outputWrite?.Dispose();
            if (!started)
            {
                outputRead?.Dispose();
                inputWrite?.Dispose();
                if (console != IntPtr.Zero) ClosePseudoConsole(console);
            }
        }
    }

    public void Resize(int columns, int rows)
    {
        lock (_gate)
            if (_console != IntPtr.Zero) ResizePseudoConsole(_console, SizeOf(columns, rows));
    }

    /// <summary>Espera o programa terminar. Falso se o tempo acabou antes.</summary>
    public bool WaitForExit(int milliseconds) => WaitForSingleObject(_process, milliseconds) == 0;

    /// <summary>Codigo de saida; so vale depois que o programa terminou.</summary>
    public int ExitCode => GetExitCodeProcess(_process, out int code) ? code : -1;

    public void Kill()
    {
        lock (_gate)
            if (!_process.IsClosed) TerminateProcess(_process, 1);
    }

    /// <summary>Fecha o console: quem ainda esta ligado a ele recebe o aviso de fechamento, e o <see cref="Output"/>
    /// chega ao fim depois do que faltava escrever.</summary>
    public void CloseConsole()
    {
        IntPtr console;
        lock (_gate) (console, _console) = (_console, IntPtr.Zero);
        if (console != IntPtr.Zero) ClosePseudoConsole(console);
    }

    public void Dispose()
    {
        CloseConsole();
        Output.Dispose();
        Input.Dispose();
        lock (_gate) _process.Dispose();
    }

    private static Coord SizeOf(int columns, int rows) =>
        new() { X = (short)Math.Clamp(columns, 1, short.MaxValue), Y = (short)Math.Clamp(rows, 1, short.MaxValue) };

    // ───────────── API do Windows ─────────────
    private const nint AttributePseudoConsole = 0x20016;
    private const int UseStdHandles = 0x100, ExtendedStartupInfo = 0x80000;

    [StructLayout(LayoutKind.Sequential)]
    private struct Coord { public short X, Y; }

    [StructLayout(LayoutKind.Sequential)]
    private struct StartupInfo
    {
        public int Size;
        public IntPtr Reserved, Desktop, Title;
        public int X, Y, XSize, YSize, XCountChars, YCountChars, FillAttribute, Flags;
        public short ShowWindow, Reserved2Size;
        public IntPtr Reserved2, StdInput, StdOutput, StdError;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct StartupInfoEx { public StartupInfo Info; public IntPtr AttributeList; }

    [StructLayout(LayoutKind.Sequential)]
    private struct ProcessInformation { public IntPtr Process, Thread; public int ProcessId, ThreadId; }

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool CreatePipe(out SafeFileHandle read, out SafeFileHandle write, IntPtr security, int size);
    [DllImport("kernel32.dll")]
    private static extern int CreatePseudoConsole(Coord size, SafeFileHandle input, SafeFileHandle output, int flags, out IntPtr console);
    [DllImport("kernel32.dll")] private static extern int ResizePseudoConsole(IntPtr console, Coord size);
    [DllImport("kernel32.dll")] private static extern void ClosePseudoConsole(IntPtr console);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool InitializeProcThreadAttributeList(IntPtr list, int count, int flags, ref nint size);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool UpdateProcThreadAttribute(IntPtr list, int flags, nint attribute, IntPtr value, nint size, IntPtr previous, IntPtr returned);
    [DllImport("kernel32.dll")] private static extern void DeleteProcThreadAttributeList(IntPtr list);
    [DllImport("kernel32.dll", EntryPoint = "CreateProcessW", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool CreateProcess(string? application, [In, Out] char[] command, IntPtr processSecurity, IntPtr threadSecurity,
        bool inheritHandles, int flags, IntPtr environment, string folder, ref StartupInfoEx startup, out ProcessInformation info);
    [DllImport("kernel32.dll")] private static extern bool SetConsoleCtrlHandler(IntPtr handler, bool add);
    [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll")] private static extern int WaitForSingleObject(SafeProcessHandle process, int milliseconds);
    [DllImport("kernel32.dll")] private static extern bool GetExitCodeProcess(SafeProcessHandle process, out int code);
    [DllImport("kernel32.dll")] private static extern bool TerminateProcess(SafeProcessHandle process, int code);
}
