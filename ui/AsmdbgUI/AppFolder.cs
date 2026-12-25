using System.Runtime.InteropServices;
using System.Text;

namespace AsmdbgUI;

/// <summary>Pasta dos dados do usuario: %LOCALAPPDATA%\asmdbg, ou, dentro de um pacote MSIX (Microsoft Store), o lugar
/// privado do pacote pelo caminho real, que os programas de fora dele tambem enxergam. Mesma regra do nucleo
/// (core/base/app_folder.h); medida em docs/msix/MEDICAO.md.</summary>
public static class AppFolder
{
    public static string Root { get; } =
        In(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), PackageFamily());

    /// <summary>A pasta para um %LOCALAPPDATA% e um nome de familia de pacote (null: fora de pacote).</summary>
    internal static string In(string local, string? packageFamily) => packageFamily == null
        ? Path.Combine(local, "asmdbg")
        : Path.Combine(local, "Packages", packageFamily, "LocalCache", "Local", "asmdbg");

    private static string? PackageFamily()
    {
        int length = 256;
        var name = new StringBuilder(length);
        return GetCurrentPackageFamilyName(ref length, name) == 0 ? name.ToString() : null;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetCurrentPackageFamilyName(ref int length, StringBuilder name);
}
