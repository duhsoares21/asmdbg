using System.IO.Compression;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using Microsoft.Win32;

namespace AsmdbgSetup;

/// <summary>Instalacao por usuario: extrai o pacote, cria o atalho no Menu Iniciar e a entrada de
/// desinstalacao (HKCU). Nada de administrador, nada fora do perfil do usuario.</summary>
public static class Installer
{
    public const string AppName = "asmdbg";
    public const string Version = "0.8.0";
    private const string UninstallKey = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\asmdbg";
    /// <summary>Associacao das gravacoes do TimeFlow (FX4c): .tflow -> ProgId -> TimeFlow.exe "%1". O desinstalador
    /// (core/uninstall.c) apaga as duas chaves quando o comando aponta para a pasta instalada.</summary>
    public const string ClassesKey = @"Software\Classes";
    public const string TflowExtension = ".tflow";
    public const string TflowProgId = "asmdbg.tflow";
    public const string TflowTypeName = "Gravação do TimeFlow";

    public static string DefaultDir => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "asmdbg");
    public static string ShortcutPath => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Programs), "asmdbg.lnk");

    public static Stream? Payload() => typeof(Installer).Assembly.GetManifestResourceStream("payload.zip");

    /// <summary>Extrai o pacote em dir (substitui uma instalacao anterior, inclusive o python\ e o
    /// uninstall.exe das versoes ate a 0.4), cria o atalho e registra o uninstall.exe do pacote.</summary>
    public static void Install(string dir, bool shortcut, Action<int, string>? progress = null)
    {
        using var payload = Payload() ?? throw new InvalidOperationException("instalador sem pacote (payload.zip): gere com tools/build_dist.py");
        dir = Path.TrimEndingDirectorySeparator(Path.GetFullPath(dir));
        PlaceFiles(payload, dir, progress);
        string uninstall = Path.Combine(dir, "uninstall.exe");
        string exe = Path.Combine(dir, "AsmdbgUI.exe");
        if (shortcut) CreateShortcut(ShortcutPath, exe, dir, "asmdbg - depurador NASM + C");
        RegisterTflow(dir);
        using var key = Registry.CurrentUser.CreateSubKey(UninstallKey);
        key.SetValue("DisplayName", "asmdbg");
        key.SetValue("DisplayVersion", Version);
        key.SetValue("Publisher", "asmdbg");
        key.SetValue("InstallLocation", dir);
        key.SetValue("DisplayIcon", exe);
        key.SetValue("UninstallString", $"\"{uninstall}\"");
        key.SetValue("QuietUninstallString", $"\"{uninstall}\" /S");
        key.SetValue("NoModify", 1, RegistryValueKind.DWord);
        key.SetValue("NoRepair", 1, RegistryValueKind.DWord);
        key.SetValue("EstimatedSize", (int)(DirSize(dir) / 1024), RegistryValueKind.DWord);
        progress?.Invoke(100, "pronto");
    }

    /// <summary>Duplo clique num .tflow abre o TimeFlow.exe da pasta instalada (por usuario, em HKCU\Software\Classes;
    /// `classes` muda a raiz so nos testes). O icone e o do asmdbg (o TimeFlow.exe nao tem icone proprio).</summary>
    public static void RegisterTflow(string dir, string classes = ClassesKey)
    {
        string timeflow = Path.Combine(dir, "TimeFlow.exe");
        using (var prog = Registry.CurrentUser.CreateSubKey($@"{classes}\{TflowProgId}"))
        {
            prog.SetValue("", TflowTypeName);
            prog.SetValue("FriendlyTypeName", TflowTypeName);
            using (var icon = prog.CreateSubKey("DefaultIcon")) icon.SetValue("", $"\"{Path.Combine(dir, "AsmdbgUI.exe")}\",0");
            using (var open = prog.CreateSubKey(@"shell\open\command")) open.SetValue("", $"\"{timeflow}\" \"%1\"");
        }
        using (var ext = Registry.CurrentUser.CreateSubKey($@"{classes}\{TflowExtension}"))
        {
            ext.SetValue("", TflowProgId);
            using var progids = ext.CreateSubKey("OpenWithProgids");
            progids.SetValue(TflowProgId, "");
        }
        if (classes == ClassesKey) SHChangeNotify(ShcneAssocChanged, 0, IntPtr.Zero, IntPtr.Zero);
    }

    private const int ShcneAssocChanged = 0x08000000;
    [DllImport("shell32.dll")] private static extern void SHChangeNotify(int eventId, uint flags, IntPtr item1, IntPtr item2);

    public static string? InstalledDir()
    {
        using var key = Registry.CurrentUser.OpenSubKey(UninstallKey);
        return key?.GetValue("InstallLocation") as string;
    }

    /// <summary>Troca a pasta do programa pela do pacote sem nunca deixa-la pela metade: extrai tudo ao lado, tira a antiga do
    /// caminho e poe a nova. O Windows nao deixa mover a pasta de um programa aberto; nesse caso a instalacao anterior continua
    /// inteira.</summary>
    internal static void PlaceFiles(Stream payload, string dir, Action<int, string>? progress = null)
    {
        bool replaces = Directory.Exists(dir) && Directory.EnumerateFileSystemEntries(dir).Any();
        if (replaces && !File.Exists(Path.Combine(dir, "AsmdbgUI.exe")))
            throw new InvalidOperationException($"a pasta {dir} nao esta vazia e nao e uma instalacao do asmdbg: escolha outra");
        if (replaces && RunningFrom(dir) is { Count: > 0 } running) throw new ProgramOpenException(running);
        string incoming = dir + ".asmdbg-new", previous = dir + ".asmdbg-old";
        RemoveFolder(incoming);     // o que uma instalacao interrompida deixou
        try
        {
            Extract(payload, incoming, progress);
            if (Directory.Exists(dir))
            {
                RemoveFolder(previous);
                Move(dir, previous);
            }
            try { Move(incoming, dir); }
            catch when (Directory.Exists(previous) && !Directory.Exists(dir)) { Move(previous, dir); throw; }
        }
        catch
        {
            try { RemoveFolder(incoming); } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
            throw;
        }
        // a versao nova ja esta no lugar: uma sobra da antiga nao e motivo para dizer que falhou
        try { RemoveFolder(previous); } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
    }

    private static void Extract(Stream payload, string folder, Action<int, string>? progress)
    {
        using var zip = new ZipArchive(payload, ZipArchiveMode.Read);
        Directory.CreateDirectory(folder);
        string root = folder + Path.DirectorySeparatorChar;
        int n = 0, total = zip.Entries.Count;
        foreach (var e in zip.Entries)
        {
            string target = Path.GetFullPath(Path.Combine(folder, e.FullName));
            if (!target.StartsWith(root, StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("caminho fora da pasta: " + e.FullName);
            if (e.FullName.EndsWith('/')) { Directory.CreateDirectory(target); continue; }
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            e.ExtractToFile(target, overwrite: true);
            if (++n % 50 == 0 || n == total) progress?.Invoke(n * 100 / Math.Max(1, total), e.FullName);
        }
    }

    /// <summary>O antivirus pode estar lendo os arquivos recem-gravados: insiste por alguns segundos.</summary>
    private static void Move(string from, string to)
    {
        for (int attempt = 0; ; attempt++)
        {
            try { Directory.Move(from, to); return; }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                if (attempt == 20) throw new IOException($"algum programa está usando a pasta {from}: feche-o e tente de novo", ex);
                Thread.Sleep(250);
            }
        }
    }

    /// <summary>Os programas abertos a partir da pasta, pelo nome.</summary>
    internal static List<string> RunningFrom(string dir)
    {
        string root = Path.TrimEndingDirectorySeparator(Path.GetFullPath(dir)) + Path.DirectorySeparatorChar;
        var names = new List<string>();
        foreach (var process in System.Diagnostics.Process.GetProcesses())
            using (process)
            {
                try
                {
                    if (process.MainModule?.FileName.StartsWith(root, StringComparison.OrdinalIgnoreCase) == true) names.Add(process.ProcessName);
                }
                catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or InvalidOperationException) { }   // de outro usuario, ou ja fechou
            }
        return names.Distinct().Order().ToList();
    }

    private static void RemoveFolder(string dir)
    {
        if (!Directory.Exists(dir)) return;
        foreach (var f in Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories)) File.SetAttributes(f, FileAttributes.Normal);
        Directory.Delete(dir, recursive: true);
    }

    private static long DirSize(string dir) =>
        Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories).Sum(f => new FileInfo(f).Length);

    // ---- atalho .lnk pela interface IShellLinkW (API do Windows, COM) ----
    [ComImport, Guid("00021401-0000-0000-C000-000000000046")]
    private class ShellLink;

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("000214F9-0000-0000-C000-000000000046")]
    private interface IShellLinkW
    {
        void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszFile, int cch, IntPtr pfd, uint fFlags);
        void GetIDList(out IntPtr ppidl);
        void SetIDList(IntPtr pidl);
        void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszName, int cch);
        void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string pszName);
        void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszDir, int cch);
        void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string pszDir);
        void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszArgs, int cch);
        void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string pszArgs);
        void GetHotkey(out short pwHotkey);
        void SetHotkey(short wHotkey);
        void GetShowCmd(out int piShowCmd);
        void SetShowCmd(int iShowCmd);
        void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszIconPath, int cch, out int piIcon);
        void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string pszIconPath, int iIcon);
        void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string pszPathRel, uint dwReserved);
        void Resolve(IntPtr hwnd, uint fFlags);
        void SetPath([MarshalAs(UnmanagedType.LPWStr)] string pszFile);
    }

    public static void CreateShortcut(string lnk, string target, string workDir, string description)
    {
        var link = (IShellLinkW)new ShellLink();
        link.SetPath(target);
        link.SetWorkingDirectory(workDir);
        link.SetDescription(description);
        link.SetIconLocation(target, 0);
        Directory.CreateDirectory(Path.GetDirectoryName(lnk)!);
        ((IPersistFile)link).Save(lnk, true);
        Marshal.FinalReleaseComObject(link);
    }
}

/// <summary>A instalacao que seria trocada esta aberta.</summary>
public sealed class ProgramOpenException(IReadOnlyList<string> programs)
    : IOException("feche o asmdbg antes (aberto agora: " + string.Join(", ", programs) + ")");
