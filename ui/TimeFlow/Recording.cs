using System.Globalization;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace TimeFlow;

/// <summary>Um trecho executado (bloco basico como rodou): tick da 1a instrucao, quantas, onde.</summary>
public sealed record RunInfo(long Tick, long Count, long Start, string? File, int? Line, string Src, string Text,
    string Function, string Label, int? LastLine = null);

/// <summary>Onde a gravacao esta num tick: a instrucao, a funcao, os trechos em volta (o atual = Current).</summary>
public sealed record AtInfo(long Tick, bool End, long? Addr, string? File, int? Line, string Src, string Text,
    string Function, string Label, List<RunInfo> Runs, int? Current, long? RunIndex)
{
    public RunInfo? Run => Current is int c && c < Runs.Count ? Runs[c] : null;

    /// <summary>O rotulo sem o nome da funcao na frente (NASM chama o local .x de "funcao.x").</summary>
    public static string ShortLabel(string function, string label) =>
        function.Length > 0 && label.StartsWith(function + ".", StringComparison.Ordinal) ? label[function.Length..] : label;
}

public sealed record SymbolInfo(string Name, long Addr, long Size);

/// <summary>Laco que rodou (salto para tras): candidato a marcador de frame.</summary>
public sealed record LoopInfo(long Addr, long BackJumps, string? File, int? Line, string Src, string Text, string Label);

/// <summary>Mudanca de um valor: a instrucao do tick Tick escreveu e o valor passou a Hex.</summary>
public sealed record ChangeInfo(long Tick, string Hex, string Src, string Text, string Origin);

/// <summary>Uma gravacao do TimeFlow aberta no nucleo (flow_open): o que se carrega uma vez ao abrir e as
/// perguntas por tick. A navegacao (bloco, frame, reproducao) e calculada aqui, sem a janela, para ser testada.</summary>
public sealed partial class FlowRecording
{
    private readonly Backend _backend;
    private readonly Dictionary<string, string> _sourceText = new(StringComparer.OrdinalIgnoreCase);

    public string FilePath { get; }
    public string Machine { get; private set; } = "";
    public string Program { get; private set; } = "";
    public string Root { get; private set; } = "";
    public long BaseTick { get; private set; }
    public long NowTick { get; private set; }
    public long Runs { get; private set; }
    public long Writes { get; private set; }
    public long DroppedRuns { get; private set; }
    public long Ring { get; private set; }
    public long Used { get; private set; }
    public List<string> Sources { get; } = [];
    public List<SymbolInfo> Symbols { get; } = [];
    /// <summary>Simbolo -> o que a analise estatica sabe dele (read, write, index, pointer, condition, loop).</summary>
    public Dictionary<string, HashSet<string>> Facts { get; } = new(StringComparer.Ordinal);
    /// <summary>(arquivo, linha) -> passagens na gravacao inteira.</summary>
    public Dictionary<(string File, int Line), long> Hits { get; } = [];
    public List<LoopInfo> Loops { get; } = [];
    public long? SuggestedFrame { get; private set; }
    /// <summary>Endereco do marcador de frame (null = sem frames, so instrucoes).</summary>
    public long? FrameAddr { get; private set; }
    /// <summary>Ticks de cada passagem pelo marcador, em ordem.</summary>
    public List<long> Frames { get; } = [];

    private FlowRecording(Backend backend, string path)
    {
        _backend = backend;
        FilePath = path;
    }

    private static long L(JsonNode? n) => n == null ? 0 : n.GetValue<long>();
    private static string S(JsonNode? n) => n?.GetValue<string>() ?? "";
    private static int? I(JsonNode? n) => n == null ? null : n.GetValue<int>();

    /// <summary>Abre o arquivo no nucleo e carrega o que a janela usa o tempo todo; o marcador de frame
    /// comeca no sugerido (o laco mais externo que rodou mais de uma vez).</summary>
    public static async Task<FlowRecording> Open(Backend backend, string path)
    {
        var rec = new FlowRecording(backend, path);
        var st = await backend.Call("flow_open", new { path }) as JsonObject ?? throw new InvalidOperationException("flow_open sem resposta");
        rec.FilePathOpened = S(st["file"]);
        rec.Machine = S(st["machine"]);
        rec.Program = S(st["program"]);
        rec.Root = S(st["root"]);
        rec.ReadStatus(st);
        if (await backend.Call("flow_sources") is JsonObject src)
            foreach (var s in src["sources"]?.AsArray() ?? []) rec.Sources.Add(S(s));
        if (await backend.Call("flow_symbols") is JsonObject sym)
            foreach (var s in sym["symbols"]?.AsArray() ?? [])
                rec.Symbols.Add(new SymbolInfo(S(s!["name"]), L(s["addr"]), L(s["size"])));
        if (await backend.Call("flow_facts") is JsonObject facts)
            foreach (var f in facts["facts"]?.AsArray() ?? [])
            {
                string name = S(f!["symbol"]);
                if (!rec.Facts.TryGetValue(name, out var set)) rec.Facts[name] = set = [];
                foreach (var flag in f["flags"]?.AsArray() ?? []) set.Add(S(flag));
            }
        if (await backend.Call("flow_hits") is JsonObject hits)
            foreach (var h in hits["lines"]?.AsArray() ?? [])
                rec.Hits[(S(h!["file"]), h["line"]!.GetValue<int>())] = L(h["count"]);
        if (await backend.Call("flow_loops") is JsonObject loops)
        {
            foreach (var l in loops["loops"]?.AsArray() ?? [])
                rec.Loops.Add(new LoopInfo(L(l!["addr"]), L(l["back_jumps"]), l["file"]?.GetValue<string>(), I(l["line"]),
                    S(l["src"]), S(l["text"]), S(l["label"])));
            rec.SuggestedFrame = loops["suggested"] is JsonNode sug ? sug.GetValue<long>() : null;
        }
        await rec.SetFrameMarker(rec.SuggestedFrame);
        await rec.LoadCompareInfo();
        return rec;
    }

    /// <summary>O caminho completo que o nucleo abriu.</summary>
    public string FilePathOpened { get; private set; } = "";

    private void ReadStatus(JsonObject st)
    {
        BaseTick = L(st["base_tick"]);
        NowTick = L(st["now_tick"]);
        Runs = L(st["runs"]);
        Writes = L(st["writes"]);
        DroppedRuns = L(st["dropped_runs"]);
        Ring = L(st["ring"]);
        Used = L(st["used"]);
    }

    /// <summary>Troca o marcador de frame (null = nenhum: a navegacao por frame fica desligada).</summary>
    public async Task SetFrameMarker(long? addr)
    {
        Frames.Clear();
        FrameAddr = addr;
        if (addr is not long a) return;
        if (await _backend.Call("flow_frames", new { addr = a }) is JsonObject res)
            foreach (var t in res["ticks"]?.AsArray() ?? []) Frames.Add(t!.GetValue<long>());
    }

    /// <summary>Marcador de frame numa linha do fonte (a 1a instrucao dela).</summary>
    public async Task SetFrameMarker(string file, int line)
    {
        Frames.Clear();
        var res = await _backend.Call("flow_frames", new { file, line }) as JsonObject;
        FrameAddr = res?["addr"]?.GetValue<long>();
        foreach (var t in res?["ticks"]?.AsArray() ?? []) Frames.Add(t!.GetValue<long>());
    }

    /// <summary>Ticks de cada execucao da linha (a 1a instrucao dela), em ordem.</summary>
    public async Task<List<long>> Passes(string file, int line)
    {
        var list = new List<long>();
        try
        {
            if (await _backend.Call("flow_frames", new { file, line }) is JsonObject res)
                foreach (var t in res["ticks"]?.AsArray() ?? []) list.Add(t!.GetValue<long>());
        }
        catch (BackendException) { }    // linha sem instrucao
        return list;
    }

    public async Task<AtInfo> At(long tick, int around)
    {
        var o = await _backend.Call("flow_at", new { tick, around }) as JsonObject ?? throw new InvalidOperationException("flow_at sem resposta");
        var runs = new List<RunInfo>();
        foreach (var r in o["runs"]?.AsArray() ?? [])
            runs.Add(new RunInfo(L(r!["tick"]), L(r["count"]), L(r["start"]), r["file"]?.GetValue<string>(), I(r["line"]),
                S(r["src"]), S(r["text"]), S(r["function"]), S(r["label"]), I(r["last_line"])));
        return new AtInfo(L(o["tick"]), o["end"]?.GetValue<bool>() == true, o["addr"]?.GetValue<long>(),
            o["file"]?.GetValue<string>(), I(o["line"]), S(o["src"]), S(o["text"]), S(o["function"]), S(o["label"]),
            runs, I(o["current"]), o["run_index"]?.GetValue<long>());
    }

    public async Task<JsonObject?> Screen(long tick) => await _backend.Call("flow_screen", new { tick, pixels = true }) as JsonObject;

    public async Task<string> Value(SymbolInfo v, long tick)
    {
        var o = await _backend.Call("flow_value", new { addr = v.Addr, size = v.Size, tick }) as JsonObject;
        return S(o?["hex"]);
    }

    public async Task<JsonObject?> LastWrite(SymbolInfo v, long tick) =>
        await _backend.Call("flow_last_write", new { addr = v.Addr, size = v.Size, tick }) as JsonObject;

    public async Task<List<ChangeInfo>> Changes(SymbolInfo v, int limit)
    {
        var list = new List<ChangeInfo>();
        if (await _backend.Call("flow_changes", new { addr = v.Addr, size = v.Size, limit }) is JsonObject o)
            foreach (var c in o["changes"]?.AsArray() ?? [])
                list.Add(new ChangeInfo(L(c!["tick"]), S(c["hex"]), S(c["src"]), S(c["text"]), S(c["origin"])));
        return list;
    }

    public async Task<string> Source(string file)
    {
        if (_sourceText.TryGetValue(file, out var text)) return text;
        var o = await _backend.Call("flow_source", new { file }) as JsonObject;
        text = S(o?["text"]);
        _sourceText[file] = text;
        return text;
    }

    public async Task Save(string path) => await _backend.Call("flow_save", new { path });

    // ───────────── navegacao (sem servidor) ─────────────

    public long Clamp(long tick) => Math.Clamp(tick, BaseTick, NowTick);

    /// <summary>Proximo bloco: a instrucao logo depois do trecho atual (o fim da gravacao no ultimo).</summary>
    public long NextBlock(AtInfo at) => at.Run is RunInfo r ? Clamp(r.Tick + r.Count) : NowTick;

    /// <summary>Bloco anterior: o inicio do trecho atual se o cursor esta no meio dele, senao o do anterior.</summary>
    public long PrevBlock(AtInfo at)
    {
        if (at.Run is RunInfo r)
        {
            if (at.Tick > r.Tick) return r.Tick;
            int c = at.Current!.Value;
            return c > 0 ? at.Runs[c - 1].Tick : BaseTick;
        }
        return at.Runs.Count > 0 ? at.Runs[^1].Tick : BaseTick;     // no fim: o ultimo trecho
    }

    /// <summary>Quantos frames comecaram ate o tick (0 = antes do primeiro).</summary>
    public int FrameNumber(long tick)
    {
        int i = Frames.BinarySearch(tick);
        return i >= 0 ? i + 1 : ~i;
    }

    public long? NextFrame(long tick)
    {
        int i = Frames.BinarySearch(tick);
        i = i >= 0 ? i + 1 : ~i;
        return i < Frames.Count ? Frames[i] : null;
    }

    public long? PrevFrame(long tick)
    {
        int i = Frames.BinarySearch(tick);
        i = i >= 0 ? i - 1 : ~i - 1;
        return i >= 0 ? Frames[i] : null;
    }

    /// <summary>Um passo da reproducao: o proximo frame quando ha marcador; sem marcador, 1/600 da gravacao
    /// (cerca de 20 s a 30 passos por segundo). Null = chegou ao fim.</summary>
    public long? PlayStep(long tick)
    {
        if (tick >= NowTick) return null;
        if (FrameAddr != null && Frames.Count > 0) return NextFrame(tick) ?? NowTick;
        return Clamp(tick + Math.Max(1, (NowTick - BaseTick) / 600));
    }

    // ───────────── valores ─────────────

    public static byte[] Bytes(string hex)
    {
        var b = new byte[hex.Length / 2];
        for (int i = 0; i < b.Length; i++) b[i] = byte.Parse(hex.AsSpan(i * 2, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture);
        return b;
    }

    /// <summary>Valor sem sinal (little-endian) de ate 8 bytes; null para tamanhos maiores.</summary>
    public static ulong? Number(string hex)
    {
        if (hex.Length == 0 || hex.Length > 16) return null;
        ulong v = 0;
        var b = Bytes(hex);
        for (int i = b.Length - 1; i >= 0; i--) v = v << 8 | b[i];
        return v;
    }

    /// <summary>Texto do valor: decimal e hexa para 1, 2, 4 ou 8 bytes; bytes em hexa para os outros tamanhos.</summary>
    public static string ValueText(string hex)
    {
        if (hex.Length == 0) return "?";
        int size = hex.Length / 2;
        if (size is 1 or 2 or 4 or 8 && Number(hex) is ulong v)
            return $"{v.ToString(CultureInfo.InvariantCulture)} · 0x{v.ToString("X" + size * 2, CultureInfo.InvariantCulture)}";
        var b = Bytes(hex);
        string s = string.Join(" ", b.Take(16).Select(x => x.ToString("x2", CultureInfo.InvariantCulture)));
        return b.Length > 16 ? s + " …" : s;
    }

    /// <summary>Variaveis do painel Estado sem escolha manual: os simbolos de dados que o codigo usa (fatos
    /// estaticos), em ordem de endereco.</summary>
    public List<SymbolInfo> DefaultVariables(int max) =>
        Symbols.Where(s => Facts.ContainsKey(s.Name)).OrderBy(s => s.Addr).ThenBy(s => s.Name, StringComparer.Ordinal).Take(max)
            .Select(s => s with { Size = Math.Clamp(s.Size, 1, 64) }).ToList();

    /// <summary>"nome", "nome,tamanho", "0x1234", "1234h" ou "0x1234,4" -> simbolo do painel (null = invalido).</summary>
    public SymbolInfo? ParseVariable(string text)
    {
        string t = text.Trim();
        if (t.Length == 0) return null;
        long? size = null;
        int comma = t.LastIndexOf(',');
        if (comma > 0)
        {
            if (!long.TryParse(t[(comma + 1)..].Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out long sz) || sz < 1 || sz > 4096) return null;
            size = sz;
            t = t[..comma].Trim();
        }
        var sym = Symbols.FirstOrDefault(s => s.Name == t);
        if (sym != null) return size is long z ? sym with { Size = z } : sym;
        long addr;
        if (t.StartsWith("0x", StringComparison.OrdinalIgnoreCase) && long.TryParse(t[2..], NumberStyles.HexNumber, CultureInfo.InvariantCulture, out addr)) { }
        else if (t.EndsWith('h') && long.TryParse(t[..^1], NumberStyles.HexNumber, CultureInfo.InvariantCulture, out addr)) { }
        else if (!long.TryParse(t, NumberStyles.Integer, CultureInfo.InvariantCulture, out addr)) return null;
        return new SymbolInfo($"0x{addr:X}", addr, size ?? 1);
    }
}
