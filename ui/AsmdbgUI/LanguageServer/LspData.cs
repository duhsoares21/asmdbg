using System.Net;
using System.Text;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Erro, aviso ou informacao do language server (linhas e colunas a partir de 0; coluna em UTF-16, como o C#).</summary>
public sealed record LspDiagnostic(string Severity, int Line, int Col, int EndLine, int EndCol, string Message, string Source, string Code)
{
    /// <summary>O diagnostico como veio, para pedir a correcao dele (alguns servers guardam dados ai).</summary>
    public string Raw { get; init; } = "{}";
    /// <summary>Pagina que explica a regra, ou "".</summary>
    public string Help { get; init; } = "";

    /// <summary>"Ruff F401", ou so a parte que existe.</summary>
    public string Label => Source.Length > 0 && Code.Length > 0 ? Source + " " + Code : Source + Code;

    /// <summary>Nome da regra: o codigo; se ele e so um numero, com a origem na frente (ts2304); sem codigo, a origem.</summary>
    public string Id => Code.Length == 0 ? Source.Length > 0 ? Source : "lsp" : Code.All(char.IsAsciiDigit) ? Source + Code : Code;

    // Raw e Help ficam fora: o mesmo erro pode vir duas vezes com dados diferentes
    public bool Equals(LspDiagnostic? o) => o != null && (Severity, Line, Col, EndLine, EndCol, Message, Source, Code) == (o.Severity, o.Line, o.Col, o.EndLine, o.EndCol, o.Message, o.Source, o.Code);
    public override int GetHashCode() => HashCode.Combine(Severity, Line, Col, EndLine, EndCol, Message, Source, Code);
}

/// <summary>Leitura das partes do protocolo que o asmdbg usa.</summary>
public static class Lsp
{
    /// <summary>file:///C:/pasta/a%23b.c. Tudo o que nao e letra, digito ou -._~ vai escapado.</summary>
    public static string UriOf(string path)
    {
        string full = Path.GetFullPath(path);
        bool unc = full.StartsWith(@"\\", StringComparison.Ordinal);
        var parts = full.TrimStart('\\').Split('\\').Select((p, i) => i == 0 && !unc ? p : Uri.EscapeDataString(p));
        return (unc ? "file://" : "file:///") + string.Join('/', parts);
    }

    /// <summary>Caminho do Windows de um file:, ou null para outro esquema (jdt:, deno:...).</summary>
    public static string? PathOf(string? uri)
    {
        if (uri == null || !uri.StartsWith("file://", StringComparison.OrdinalIgnoreCase)) return null;
        string rest = Uri.UnescapeDataString(uri["file://".Length..]);
        if (rest.StartsWith('/')) rest = rest[1..];
        else if (rest.Length > 0) rest = "//" + rest;
        if (rest.Length < 2) return null;
        if (rest[1] == ':') rest = char.ToUpperInvariant(rest[0]) + rest[1..]; // alguns mandam c%3A
        try { return Path.GetFullPath(rest.Replace('/', '\\')); }
        catch (Exception ex) when (ex is ArgumentException or NotSupportedException or IOException) { return null; }
    }

    public static JsonObject Position(int line, int col) => new() { ["line"] = line, ["character"] = col };

    /// <summary>Range como (linha, coluna, linha final, coluna final); null se nao tem o formato.</summary>
    public static (int Line, int Col, int EndLine, int EndCol)? Range(JsonNode? range)
    {
        if (range?["start"] is not JsonObject a || range["end"] is not JsonObject b) return null;
        return (Int(a["line"]), Int(a["character"]), Int(b["line"]), Int(b["character"]));
    }

    private static int Int(JsonNode? n) => n is JsonValue v ? v.TryGetValue(out int i) ? i : v.TryGetValue(out long l) ? (int)Math.Clamp(l, 0, int.MaxValue) : 0 : 0;

    public static string Text(JsonNode? n) => n is JsonValue v && v.TryGetValue(out string? s) ? s : "";

    public static List<LspDiagnostic> Diagnostics(JsonNode? list)
    {
        var result = new List<LspDiagnostic>();
        foreach (var d in list as JsonArray ?? [])
        {
            if (d == null || Range(d["range"]) is not { } r) continue;
            // 4 = dica (codigo sem uso, por exemplo): e para esmaecer o texto, nao para listar
            string? severity = Int(d["severity"]) switch { 0 or 1 => "error", 2 => "warning", 3 => "info", _ => null };
            if (severity == null) continue;
            // a mensagem tambem pode ser MarkupContent (LSP 3.18)
            string message = Text(d["message"]) is { Length: > 0 } m ? m : Text((d["message"] as JsonObject)?["value"]);
            string code = d["code"] is JsonValue c ? c.ToString() : "", source = Text(d["source"]);
            result.Add(new LspDiagnostic(severity, r.Line, r.Col, r.EndLine, r.EndCol, message, source, code)
            {
                Raw = d.ToJsonString(), Help = Text((d["codeDescription"] as JsonObject)?["href"]),
            });
        }
        return result;
    }

    /// <summary>Destinos de definition/references: Location, lista de Location ou de LocationLink.</summary>
    public static List<(string Path, int Line, int Col, int Length)> Locations(JsonNode? result)
    {
        var found = new List<(string, int, int, int)>();
        foreach (var l in result is JsonArray a ? a.ToList() : [result])
        {
            if (l is not JsonObject o || PathOf(Text(o["uri"] ?? o["targetUri"])) is not { } path) continue;
            if (Range(o["range"] ?? o["targetSelectionRange"] ?? o["targetRange"]) is not { } r) continue;
            var item = (path, r.Line + 1, r.Col, r.EndLine == r.Line ? Math.Max(0, r.EndCol - r.Col) : 0);
            if (!found.Contains(item)) found.Add(item);
        }
        return found;
    }

    /// <summary>Trocas de um WorkspaceEdit por arquivo, com a versao do texto a que se referem; null se ele tambem cria,
    /// renomeia ou apaga arquivos, ou se um destino nao e um arquivo do disco.</summary>
    public static List<(string Path, int? Version, List<TextEdit> Edits)>? WorkspaceEdits(JsonNode? edit)
    {
        var files = new List<(string, int?, List<TextEdit>)>();
        bool Add(JsonNode? uri, int? version, JsonNode? edits)
        {
            if (PathOf(Text(uri)) is not { } path) return false;
            var list = (edits as JsonArray ?? []).Select(Edit).OfType<TextEdit>().ToList();
            if (list.Count != (edits as JsonArray ?? []).Count) return false;
            if (list.Count > 0) files.Add((path, version, list));
            return true;
        }
        if (edit?["documentChanges"] is JsonArray changes)
        {
            foreach (var c in changes)
                if (c?["textDocument"] is not JsonObject doc || !Add(doc["uri"], doc["version"] is JsonValue v && v.TryGetValue(out int n) ? n : null, c["edits"])) return null;
        }
        else foreach (var (uri, edits) in edit?["changes"] as JsonObject ?? [])
            if (!Add(uri, null, edits)) return null;
        return files;
    }

    public static TextEdit? Edit(JsonNode? edit) =>
        edit is JsonObject o && Range(o["range"] ?? o["insert"]) is { } r ? new TextEdit(r.Line, r.Col, r.EndLine, r.EndCol, Text(o["newText"])) : null;

    /// <summary>Snippet como texto comum: fica o valor sugerido de cada marca ($1, ${1:x}, ${1|a,b|}). Caret = onde a
    /// primeira marca termina (o $0 so se nao ha outra); null = no fim.</summary>
    public static (string Text, int? Caret) PlainSnippet(string snippet)
    {
        var text = new StringBuilder();
        int? caret = null, final = null;
        int first = int.MaxValue;
        Read(0, false);
        return (text.ToString(), caret ?? final);

        int Read(int i, bool nested)
        {
            while (i < snippet.Length && !(nested && snippet[i] == '}'))
            {
                char c = snippet[i];
                if (c == '\\' && i + 1 < snippet.Length && snippet[i + 1] is '$' or '}' or '\\') { text.Append(snippet[i + 1]); i += 2; continue; }
                bool braces = c == '$' && i + 1 < snippet.Length && snippet[i + 1] == '{';
                int digits = i + (braces ? 2 : 1), end = digits;
                while (c == '$' && end < snippet.Length && char.IsAsciiDigit(snippet[end])) end++;
                if (c != '$' || end == digits || !int.TryParse(snippet[digits..end], out int number)) { text.Append(c); i++; continue; }
                i = end;
                if (braces)
                {
                    if (i < snippet.Length && snippet[i] == ':') i = Read(i + 1, true);
                    else if (i < snippet.Length && snippet[i] == '|')
                    {
                        int close = snippet.IndexOf("|}", i, StringComparison.Ordinal);
                        if (close > i) { text.Append(snippet[(i + 1)..close].Split(',')[0]); i = close + 1; }
                    }
                    if (i < snippet.Length && snippet[i] == '}') i++;
                }
                if (number == 0) final ??= text.Length;
                else if (number < first) (first, caret) = (number, text.Length);
            }
            return i;
        }
    }

    /// <summary>Tipo do item (CompletionItemKind) nas etiquetas da lista do asmdbg.</summary>
    public static string KindOf(JsonNode? kind) => Int(kind) switch
    {
        2 or 3 or 4 => "function", 5 or 10 => "field", 6 => "variable", 7 or 8 or 13 or 22 or 25 => "type", 9 => "module",
        12 or 20 or 21 => "constant", 14 => "keyword", 15 => "snippet", 17 => "file", 19 => "folder", _ => "text",
    };

    // ───────────────────────── textos (hover) ─────────────────────────
    /// <summary>Linhas de um hover: MarkupContent, texto, MarkedString ou lista deles. Codigo = trecho entre cercas.</summary>
    public static List<(string Text, bool Code)> HoverLines(JsonNode? contents)
    {
        var lines = new List<(string, bool)>();
        foreach (var part in contents is JsonArray a ? a.ToList() : [contents])
        {
            if (lines.Count > 0) lines.Add(("", false));
            if (part is JsonObject o)
            {
                string value = Text(o["value"]);
                if (o["language"] != null) lines.AddRange(Split(value).Select(l => (l, true)));
                else if (Text(o["kind"]) == "plaintext") lines.AddRange(Split(value).Select(l => (l, false)));
                else Markdown(value, lines);
            }
            else Markdown(Text(part), lines);
        }
        // sem linhas vazias repetidas nem nas pontas
        for (int i = lines.Count - 1; i >= 0; i--)
            if (lines[i].Item1.Trim().Length == 0 && (i == 0 || i == lines.Count - 1 || lines[i - 1].Item1.Trim().Length == 0)) lines.RemoveAt(i);
        return lines;
    }

    private static string[] Split(string text) => text.Replace("\r\n", "\n").Split('\n');

    private static void Markdown(string text, List<(string, bool)> lines)
    {
        string? fence = null;
        foreach (string raw in Split(text))
        {
            string t = raw.Trim();
            if (fence != null)
            {
                if (t.StartsWith(fence, StringComparison.Ordinal)) fence = null;
                else lines.Add((raw, true));
                continue;
            }
            if (t.StartsWith("```", StringComparison.Ordinal) || t.StartsWith("~~~", StringComparison.Ordinal)) { fence = t[..3]; continue; }
            if (Regex.IsMatch(t, @"^([-*_])(\s*\1){2,}$")) { lines.Add(("", false)); continue; }
            lines.Add((Inline(raw.TrimEnd()), false));
        }
    }

    /// <summary>Uma linha de Markdown sem as marcas; o que esta entre crases fica como veio.</summary>
    private static string Inline(string line)
    {
        line = Regex.Replace(line, @"^\s{0,3}#{1,6}\s+", "");
        var result = new StringBuilder();
        string[] parts = line.Split('`');
        for (int i = 0; i < parts.Length; i++)
        {
            string p = parts[i];
            if (i % 2 == 0 || i == parts.Length - 1)
            {
                p = Regex.Replace(p, @"!?\[([^\]]*)\]\([^)]*\)", "$1").Replace("**", "");
                p = WebUtility.HtmlDecode(Regex.Replace(p, @"\\([!-/:-@\[-`{-~])", "$1")).Replace('\u00a0', ' ');
            }
            result.Append(p);
        }
        return result.ToString();
    }
}
