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
    public const string Version = "0.7.2";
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
        using var zip = new ZipArchive(payload, ZipArchiveMode.Read);
        if (Directory.Exists(dir) && Directory.EnumerateFileSystemEntries(dir).Any())
        {
            if (!File.Exists(Path.Combine(dir, "AsmdbgUI.exe")))
                throw new InvalidOperationException($"a pasta {dir} nao esta vazia e nao e uma instalacao do asmdbg: escolha outra");
            RemoveFiles(dir);
        }
        Directory.CreateDirectory(dir);
        string root = Path.GetFullPath(dir) + Path.DirectorySeparatorChar;
        int n = 0, total = zip.Entries.Count;
        foreach (var e in zip.Entries)
        {
            string target = Path.GetFullPath(Path.Combine(dir, e.FullName));
            if (!target.StartsWith(root, StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("caminho fora da pasta: " + e.FullName);
            if (e.FullName.EndsWith('/')) { Directory.CreateDirectory(target); continue; }
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            e.ExtractToFile(target, overwrite: true);
            if (++n % 50 == 0 || n == total) progress?.Invoke(n * 100 / Math.Max(1, total), e.FullName);
        }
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

    private static void RemoveFiles(string dir)
    {
        foreach (var f in Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories))
        {
            File.SetAttributes(f, FileAttributes.Normal);
            File.Delete(f);
        }
        foreach (var d in Directory.EnumerateDirectories(dir, "*", SearchOption.AllDirectories).OrderByDescending(d => d.Length))
            if (!Directory.EnumerateFileSystemEntries(d).Any()) Directory.Delete(d);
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
