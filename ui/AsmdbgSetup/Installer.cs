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
    public const string Version = "0.3.0";
    private const string UninstallKey = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\asmdbg";

    public static string DefaultDir => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "asmdbg");
    public static string ShortcutPath => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Programs), "asmdbg.lnk");

    public static Stream? Payload() => typeof(Installer).Assembly.GetManifestResourceStream("payload.zip");

    /// <summary>Extrai o pacote em dir (substitui uma instalacao anterior), copia o instalador como
    /// uninstall.exe, cria o atalho e registra a desinstalacao.</summary>
    public static void Install(string dir, bool shortcut, Action<int, string>? progress = null)
    {
        using var payload = Payload() ?? throw new InvalidOperationException("instalador sem pacote (payload.zip): gere com tools/build_dist.py");
        using var zip = new ZipArchive(payload, ZipArchiveMode.Read);
        if (Directory.Exists(dir)) RemoveFiles(dir, keepSelf: false);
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
        string self = Environment.ProcessPath ?? "";
        string uninstall = Path.Combine(dir, "uninstall.exe");
        if (File.Exists(self) && !string.Equals(Path.GetFullPath(self), uninstall, StringComparison.OrdinalIgnoreCase))
            File.Copy(self, uninstall, overwrite: true);
        string exe = Path.Combine(dir, "AsmdbgUI.exe");
        if (shortcut) CreateShortcut(ShortcutPath, exe, dir, "asmdbg - depurador NASM + C");
        using var key = Registry.CurrentUser.CreateSubKey(UninstallKey);
        key.SetValue("DisplayName", "asmdbg");
        key.SetValue("DisplayVersion", Version);
        key.SetValue("Publisher", "asmdbg");
        key.SetValue("InstallLocation", dir);
        key.SetValue("DisplayIcon", exe);
        key.SetValue("UninstallString", $"\"{uninstall}\" /uninstall");
        key.SetValue("QuietUninstallString", $"\"{uninstall}\" /uninstall /S");
        key.SetValue("NoModify", 1, RegistryValueKind.DWord);
        key.SetValue("NoRepair", 1, RegistryValueKind.DWord);
        key.SetValue("EstimatedSize", (int)(DirSize(dir) / 1024), RegistryValueKind.DWord);
        progress?.Invoke(100, "pronto");
    }

    /// <summary>Remove a instalacao (atalho, registro e arquivos). As ferramentas e a documentacao baixadas
    /// (%LOCALAPPDATA%\asmdbg) ficam, a menos que removeData.</summary>
    public static void Uninstall(string dir, bool removeData)
    {
        if (File.Exists(ShortcutPath)) File.Delete(ShortcutPath);
        Registry.CurrentUser.DeleteSubKeyTree(UninstallKey, throwOnMissingSubKey: false);
        RemoveFiles(dir, keepSelf: true);
        if (removeData)
        {
            string data = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "asmdbg");
            if (Directory.Exists(data)) Directory.Delete(data, recursive: true);
        }
        // o uninstall.exe em execucao nao pode se apagar: um cmd espera ele sair e apaga a pasta
        string self = Environment.ProcessPath ?? "";
        if (self.StartsWith(Path.GetFullPath(dir), StringComparison.OrdinalIgnoreCase))
        {
            var psi = new System.Diagnostics.ProcessStartInfo("cmd.exe",
                $"/c ping -n 3 127.0.0.1 > nul & del /f /q \"{self}\" & rmdir /s /q \"{dir}\"")
            { CreateNoWindow = true, UseShellExecute = false };
            System.Diagnostics.Process.Start(psi);
        }
        else if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
    }

    public static string? InstalledDir()
    {
        using var key = Registry.CurrentUser.OpenSubKey(UninstallKey);
        return key?.GetValue("InstallLocation") as string;
    }

    private static void RemoveFiles(string dir, bool keepSelf)
    {
        string self = Path.GetFullPath(Environment.ProcessPath ?? "");
        foreach (var f in Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories))
        {
            if (keepSelf && string.Equals(Path.GetFullPath(f), self, StringComparison.OrdinalIgnoreCase)) continue;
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
