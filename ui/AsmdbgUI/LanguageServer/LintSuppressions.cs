using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Achados dos language servers que o usuario escolheu nao ver, em PASTA/.asmdbg/lints.json:
/// {"src/a.py:12": ["F401"], "src/a.py:*": [...], "*:*": [...]}. As chaves sao as do suppress.toml dos projetos, mas em outro
/// arquivo: a analise do asmdbg recusa regras que ela nao conhece.</summary>
public sealed class LintSuppressions
{
    private static readonly JsonSerializerOptions Format = new() { WriteIndented = true, Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping };
    private readonly Dictionary<string, List<string>> _entries = new(StringComparer.OrdinalIgnoreCase);
    private (long Time, long Size) _stamp;

    public LintSuppressions(string folder)
    {
        FilePath = Path.Combine(folder, ".asmdbg", "lints.json");
        Reload();
    }

    public string FilePath { get; }
    /// <summary>Por que o arquivo nao foi lido, ou "".</summary>
    public string Error { get; private set; } = "";

    /// <summary>Le de novo se o arquivo mudou no disco.</summary>
    public bool Reload()
    {
        var info = new FileInfo(FilePath);
        var stamp = info.Exists ? (info.LastWriteTimeUtc.Ticks, info.Length) : default;
        if (stamp == _stamp) return false;
        _stamp = stamp;
        _entries.Clear();
        Error = "";
        if (!info.Exists) return true;
        try
        {
            var root = JsonNode.Parse(File.ReadAllText(FilePath), documentOptions: new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true });
            if (root is not JsonObject table) throw new JsonException("esperado um objeto { }");
            foreach (var (key, ids) in table)
                _entries[key] = ids is JsonArray list && list.All(i => Lsp.Text(i).Length > 0) ? list.Select(Lsp.Text).ToList() : throw new JsonException($"\"{key}\" precisa de uma lista de regras");
        }
        catch (Exception ex) when (ex is JsonException or ArgumentException or IOException or UnauthorizedAccessException)
        {
            _entries.Clear();
            Error = ex.Message;
        }
        return true;
    }

    /// <summary>Chave que esconde o achado, ou null. `file` e o caminho mostrado na lista.</summary>
    public string? KeyFor(string file, int line, string id)
    {
        if (_entries.Count == 0) return null;
        string escaped = PathOps.FnEscape(file);
        return new[] { $"{escaped}:{line}", $"{escaped}:*", "*:*" }.FirstOrDefault(k => _entries.TryGetValue(k, out var ids) && ids.Contains(id));
    }

    /// <summary>Guarda ou remove uma supressao; sem nenhuma, o arquivo deixa de existir.</summary>
    public void Set(string key, string id, bool remove)
    {
        Reload();
        if (Error.Length > 0) throw new InvalidDataException($"{FilePath} não pôde ser lido ({Error}). Corrija ou apague esse arquivo.");
        if (!_entries.TryGetValue(key, out var ids)) _entries[key] = ids = [];
        ids.Remove(id);
        if (!remove) ids.Add(id);
        if (ids.Count == 0) _entries.Remove(key);
        string folder = Path.GetDirectoryName(FilePath)!;
        if (_entries.Count > 0)
        {
            Directory.CreateDirectory(folder);
            var table = new JsonObject(_entries.OrderBy(e => e.Key, StringComparer.Ordinal).Select(e => KeyValuePair.Create(e.Key, (JsonNode?)new JsonArray(e.Value.Select(i => (JsonNode?)i).ToArray()))));
            File.WriteAllText(FilePath, table.ToJsonString(Format) + "\n");
        }
        else
        {
            File.Delete(FilePath);
            if (!Directory.EnumerateFileSystemEntries(folder).Any()) Directory.Delete(folder);
        }
        var info = new FileInfo(FilePath);
        _stamp = info.Exists ? (info.LastWriteTimeUtc.Ticks, info.Length) : default;
    }
}
