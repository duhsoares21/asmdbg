using System.Text;

namespace AsmdbgUI;

/// <summary>Le e grava texto sem mudar a codificacao do arquivo: UTF-8 (com ou sem BOM), UTF-16 com BOM ou, se os bytes nao
/// sao UTF-8 valido, Windows-1252.</summary>
public static class TextFile
{
    /// <summary>Codificacao dos arquivos novos.</summary>
    public static readonly Encoding Utf8 = new UTF8Encoding(encoderShouldEmitUTF8Identifier: false);
    private static readonly Encoding Utf8Strict = new UTF8Encoding(false, throwOnInvalidBytes: true);
    private static readonly Encoding Windows1252 = CodePagesEncodingProvider.Instance.GetEncoding(1252, EncoderFallback.ExceptionFallback, DecoderFallback.ReplacementFallback)!;
    // com BOM: o preambulo volta na gravacao
    private static readonly Encoding[] WithBom = [new UTF8Encoding(true), new UnicodeEncoding(bigEndian: false, true), new UnicodeEncoding(bigEndian: true, true)];

    public static (string Text, Encoding Encoding) Read(string path) => Decode(File.ReadAllBytes(path));

    public static (string Text, Encoding Encoding) Decode(byte[] bytes)
    {
        if (BomOf(bytes) is { } marked) return (marked.GetString(bytes, marked.Preamble.Length, bytes.Length - marked.Preamble.Length), marked);
        try { return (Utf8Strict.GetString(bytes), Utf8); }
        catch (DecoderFallbackException) { return (Windows1252.GetString(bytes), Windows1252); }
    }

    internal static Encoding? BomOf(ReadOnlySpan<byte> bytes)
    {
        foreach (var e in WithBom) if (bytes.StartsWith(e.Preamble)) return e;
        return null;
    }

    /// <summary>Grava na codificacao pedida e devolve a usada: UTF-8 se o texto tem caracteres que ela nao representa.</summary>
    public static Encoding Write(string path, string text, Encoding encoding)
    {
        byte[] body;
        try { body = encoding.GetBytes(text); }
        catch (EncoderFallbackException) { encoding = Utf8; body = encoding.GetBytes(text); }
        File.WriteAllBytes(path, [.. encoding.Preamble, .. body]);
        return encoding;
    }

    public static string NameOf(Encoding encoding) => encoding switch
    {
        UTF8Encoding => encoding.Preamble.Length > 0 ? "UTF-8 com BOM" : "UTF-8",
        UnicodeEncoding => encoding.CodePage == 1201 ? "UTF-16 BE" : "UTF-16 LE",
        _ => "Windows-1252",
    };
}

/// <summary>Arquivos de texto de uma pasta qualquer, para a busca do Modo Editor.</summary>
public static class FolderFiles
{
    /// <summary>Pastas de controle de versao, dependencias e cache: ficam fora da busca (na arvore elas aparecem).</summary>
    public static readonly HashSet<string> SkippedFolders = new(StringComparer.OrdinalIgnoreCase)
        { ".git", ".hg", ".svn", ".vs", ".idea", "node_modules", "__pycache__", ".venv" };

    /// <summary>Percorre a pasta sem seguir atalhos de pasta (junction, symlink), que podem dar voltas.</summary>
    public static IEnumerable<string> Enumerate(string root)
    {
        var pending = new Stack<string>();
        pending.Push(root);
        while (pending.Count > 0)
        {
            foreach (var (path, isDir) in ProjectTree.List(pending.Pop()))
            {
                if (!isDir) yield return path;
                else if (!SkippedFolders.Contains(Path.GetFileName(path)) && !IsLink(path)) pending.Push(path);
            }
        }
    }

    private static bool IsLink(string dir)
    {
        try { return new DirectoryInfo(dir).LinkTarget != null; }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return true; }
    }
}
