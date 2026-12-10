using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Erro/aviso tirado da saida do build (nasm, gcc, ld). File null = sem arquivo (ex.: "ld returned 1");
/// Line 0 = so o arquivo (o ld sem informacao de linha), resolvido depois pelo simbolo.</summary>
public sealed record BuildDiag(string Severity, string? File, int Line, int Col, string Message, string Raw)
{
    public List<string> Notes { get; } = [];
    /// <summary>Simbolo de "undefined reference to `X'" (para achar a linha quando o ld nao da).</summary>
    public string? Symbol { get; init; }
}

/// <summary>Leitor das linhas do build: formato do nasm (arquivo:linha: error|warning:), do gcc
/// (arquivo:linha:coluna: error|warning|note:) e do ld (undefined reference, com ou sem linha,
/// objeto CMakeFiles/alvo.dir/caminho.obj), nos caminhos do Windows e do Linux/WSL.</summary>
public static class BuildDiagnostics
{
    private const string Sev = @"(?<sev>fatal error|error|warning|note)";
    // arquivo:linha[:coluna]: sev: msg (nasm e gcc); o arquivo pode ter letra de unidade (C:/...)
    private static readonly Regex Compiler = new(@"^(?<file>(?:[A-Za-z]:)?[^:]+?):(?<line>\d+):(?:(?<col>\d+):)?\s*" + Sev + @":\s*(?<msg>.*)$");
    // ld com linha: arquivo:linha:(.secao+0x..): msg
    private static readonly Regex LdLine = new(@"^(?<file>(?:[A-Za-z]:)?[^:]+?):(?<line>\d+):\(\.[\w.$]+\+0x[0-9a-fA-F]+\):\s*(?<msg>.*)$");
    // ld sem linha: [prefixo ld: ]objeto.o|.obj:[lixo:](.secao+0x..): msg
    private static readonly Regex LdObj = new(@"^(?:.*?\bld(?:\.exe)?: )?(?<obj>[^\s:]+?\.(?:obj|o))(?::.*?)?:\(\.[\w.$]+\+0x[0-9a-fA-F]+\):\s*(?<msg>.*)$");
    // ld so com nome de arquivo fonte: main.c:(.text+0x1f): msg
    private static readonly Regex LdSrc = new(@"^(?<file>[^\s:]+\.(?:c|h|asm|nasm|inc|s|S)):\(\.[\w.$]+\+0x[0-9a-fA-F]+\):\s*(?<msg>.*)$");
    // aviso do ld sobre um objeto: [ld: ]objeto.o: warning: msg
    private static readonly Regex LdObjWarn = new(@"^(?:.*?\bld(?:\.exe)?: )(?<obj>[^\s:]+?\.(?:obj|o)): " + Sev + @":\s*(?<msg>.*)$");
    // geral: [prefixo ld|collect2: ]error|warning: msg
    private static readonly Regex General = new(@"^(?:.*?\b(?:ld|collect2)(?:\.exe)?: )" + Sev + @":\s*(?<msg>.*)$");
    private static readonly Regex Undefined = new(@"undefined reference to [`'](?<sym>[^`']+)'");

    /// <summary>Lista sem os diagnosticos de um arquivo que acabou de mudar (salvo ou recarregado do disco):
    /// eles falam do texto antigo; o proximo build confere de novo e os erros de NASM ja voltam pelo
    /// analisador (BLD001) logo depois de salvar. Se nao sobra nenhum com arquivo, saem tambem os gerais
    /// ("ld returned 1 exit status"), que so acompanhavam os removidos.</summary>
    public static List<BuildDiag> WithoutFile(IReadOnlyList<BuildDiag> diags, string path)
    {
        string full = Path.GetFullPath(path);
        bool Same(BuildDiag d) => d.File != null && string.Equals(Path.GetFullPath(d.File), full, StringComparison.OrdinalIgnoreCase);
        if (!diags.Any(Same)) return [.. diags];
        var rest = diags.Where(d => !Same(d)).ToList();
        return rest.Any(d => d.File != null) ? rest : [];
    }

    public static List<BuildDiag> Parse(IEnumerable<string> lines, string? root, string? buildDir)
    {
        var list = new List<BuildDiag>();
        foreach (string raw0 in lines)
        {
            string raw = raw0.TrimEnd();
            string line = StripPrefix(raw);
            if (line.Length == 0) continue;
            BuildDiag? d = null;
            Match m;
            if ((m = LdLine.Match(line)).Success)
                d = new BuildDiag("error", Resolve(m.Groups["file"].Value, root, buildDir), int.Parse(m.Groups["line"].Value), 0, m.Groups["msg"].Value, raw) { Symbol = Sym(m) };
            else if ((m = Compiler.Match(line)).Success && !line.Contains("(.text"))
            {
                string sev = m.Groups["sev"].Value == "fatal error" ? "error" : m.Groups["sev"].Value;
                d = new BuildDiag(sev, Resolve(m.Groups["file"].Value, root, buildDir), int.Parse(m.Groups["line"].Value),
                    m.Groups["col"].Success ? int.Parse(m.Groups["col"].Value) : 0, m.Groups["msg"].Value, raw);
            }
            else if ((m = LdObjWarn.Match(line)).Success)
                d = new BuildDiag(m.Groups["sev"].Value == "note" ? "note" : m.Groups["sev"].Value.Replace("fatal ", ""), ObjectSource(m.Groups["obj"].Value, root, buildDir), 0, 0, m.Groups["msg"].Value, raw);
            else if ((m = LdObj.Match(line)).Success)
                d = new BuildDiag("error", ObjectSource(m.Groups["obj"].Value, root, buildDir), 0, 0, m.Groups["msg"].Value, raw) { Symbol = Sym(m) };
            else if ((m = LdSrc.Match(line)).Success)
                d = new BuildDiag("error", Resolve(m.Groups["file"].Value, root, buildDir), 0, 0, m.Groups["msg"].Value, raw) { Symbol = Sym(m) };
            else if ((m = General.Match(line)).Success)
                d = new BuildDiag(m.Groups["sev"].Value.Replace("fatal ", ""), null, 0, 0, m.Groups["msg"].Value, raw);
            if (d == null) continue;
            if (d.Severity == "note" && list.Count > 0 && d.File != null)
            {
                list[^1].Notes.Add(d.Message);    // nota do gcc vai junto do erro anterior
                continue;
            }
            if (list.Any(x => x.Severity == d.Severity && x.File == d.File && x.Line == d.Line && x.Message == d.Message)) continue;
            list.Add(d);
        }
        return list;
    }

    /// <summary>Tira o prefixo de progresso do ninja e o "[build] " do log da UI.</summary>
    private static string StripPrefix(string s)
    {
        if (s.StartsWith("[build] ", StringComparison.Ordinal)) s = s[8..];
        return s;
    }

    private static string? Sym(Match m)
    {
        var u = Undefined.Match(m.Groups["msg"].Value);
        return u.Success ? u.Groups["sym"].Value : null;
    }

    /// <summary>Caminho do diagnostico para o caminho do disco: absoluto (C:/ ou /mnt/c/ do WSL) ou relativo
    /// a pasta de build (onde o ninja roda) e depois a raiz do projeto.</summary>
    public static string? Resolve(string file, string? root, string? buildDir)
    {
        file = file.Trim();
        var wsl = Regex.Match(file, @"^/mnt/([a-zA-Z])/(.*)$");
        if (wsl.Success) file = wsl.Groups[1].Value.ToUpperInvariant() + ":/" + wsl.Groups[2].Value;
        try
        {
            if (Path.IsPathFullyQualified(file)) return Path.GetFullPath(file);
            foreach (string? baseDir in new[] { buildDir, root })
            {
                if (baseDir == null) continue;
                string p = Path.GetFullPath(Path.Combine(baseDir, file));
                if (File.Exists(p)) return p;
            }
            if (root != null)
            {
                // so o nome (ld do Linux: "main.c:(.text+0x1f)"): procura no projeto
                string name = Path.GetFileName(file);
                var hit = SafeFind(root, name);
                if (hit != null) return hit;
                return Path.GetFullPath(Path.Combine(root, file));
            }
        }
        catch (Exception ex) when (ex is ArgumentException or NotSupportedException or IOException) { }
        return file;
    }

    private static string? SafeFind(string root, string name)
    {
        try
        {
            return Directory.EnumerateFiles(root, name, SearchOption.AllDirectories)
                .FirstOrDefault(p => !p.Contains(Path.DirectorySeparatorChar + "cmake-build", StringComparison.OrdinalIgnoreCase)
                                     && !p.Contains(Path.DirectorySeparatorChar + ".git" + Path.DirectorySeparatorChar, StringComparison.Ordinal));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>Objeto do CMake para o fonte: CMakeFiles/alvo.dir/src/x.asm.obj -> raiz/src/x.asm.</summary>
    public static string? ObjectSource(string obj, string? root, string? buildDir)
    {
        string o = obj.Replace('\\', '/');
        var m = Regex.Match(o, @"CMakeFiles/[^/]+\.dir/(?<src>.+)\.(?:obj|o)$");
        if (m.Success && root != null)
        {
            string src = m.Groups["src"].Value;
            string p = Path.GetFullPath(Path.Combine(root, src));
            if (File.Exists(p)) return p;
            var hit = SafeFind(root, Path.GetFileName(src));
            if (hit != null) return hit;
            return p;
        }
        return Resolve(o, root, buildDir);
    }

    /// <summary>Linha onde o simbolo aparece no fonte (para o ld sem linha): de preferencia num call/jmp,
    /// senao a primeira mencao fora de comentario. 0 = nao achou.</summary>
    public static int SymbolLine(string text, string symbol)
    {
        var word = new Regex(@"(?<![\w.$@?])" + Regex.Escape(symbol) + @"(?![\w$@?])");
        var lines = text.Replace("\r\n", "\n").Split('\n');
        int first = 0;
        for (int i = 0; i < lines.Length; i++)
        {
            string code = lines[i];
            int semi = code.IndexOf(';');
            if (semi >= 0) code = code[..semi];
            int sl = code.IndexOf("//", StringComparison.Ordinal);
            if (sl >= 0) code = code[..sl];
            if (!word.IsMatch(code)) continue;
            string t = code.TrimStart();
            if (t.StartsWith("extern", StringComparison.Ordinal) || t.StartsWith("global", StringComparison.Ordinal)) { if (first == 0) first = i + 1; continue; }
            if (Regex.IsMatch(t, @"^(call|jmp)\b") || t.Contains('(')) return i + 1;
            if (first == 0) first = i + 1;
        }
        return first;
    }
}
