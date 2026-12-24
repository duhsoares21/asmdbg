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

public sealed record SymbolInfo(string Name, long Addr, long Size, long Writes = 0);

/// <summary>Laco que rodou (salto para tras): candidato a marcador de frame.</summary>
public sealed record LoopInfo(long Addr, long BackJumps, string? File, int? Line, string Src, string Text, string Label);

/// <summary>Mudanca de um valor: a instrucao do tick Tick escreveu e o valor passou a Hex.</summary>
public sealed record ChangeInfo(long Tick, string Hex, string Src, string Text, string Origin);

/// <summary>Uma escrita do diario (painel de dados dos programas de console): tick, endereco, bytes novos e a
/// instrucao que escreveu.</summary>
public sealed record DataWrite(long Tick, long Addr, int Size, string Hex, string Src, string Text, string Origin);

/// <summary>Memoria que mudou fora do codigo do projeto (DLL, CRT, outra thread, instrucao que o diario nao ve), achada
/// numa pausa ao vivo do x86-64: foi escrita entre Since e Tick (a pausa); dali em diante o valor e exato.
/// SinceStart = Since e so onde o anel comeca (pode ser mais antiga).</summary>
public sealed record OutsideInfo(long Addr, long Size, long Tick, long Since, bool SinceStart, string? Symbol);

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
    /// <summary>Escritas fora do codigo do projeto achadas nas pausas (x86-64), por tick.</summary>
    public List<OutsideInfo> Outside { get; } = [];
    public long? SuggestedFrame { get; private set; }
    /// <summary>Endereco do marcador de frame (null = sem frames, so instrucoes).</summary>
    public long? FrameAddr { get; private set; }
    /// <summary>Ticks de cada passagem pelo marcador, em ordem.</summary>
    public List<long> Frames { get; } = [];
    /// <summary>x86-64: o marcador de frame com que o programa foi compilado (null = nenhum) e o numero do frame da
    /// 1a passagem dele que ficou na gravacao (as capturas da janela usam esses numeros).</summary>
    public long? RecordedFrame { get; private set; }
    public long FirstFrame { get; private set; }
    /// <summary>Capturas da janela guardadas (x86-64; 0 = programa de console ou sem tela).</summary>
    public long Captures { get; private set; }
    /// <summary>Memoria gravada (x86-64: as secoes gravaveis do executavel).</summary>
    public long MemoryStart { get; private set; }
    public long MemorySize { get; private set; }
    public bool IsX64 => Machine == "x64";
    /// <summary>Gravacao lida do programa ao vivo (ainda sem arquivo).</summary>
    public bool IsLive { get; private set; }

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
        await rec.Load(st);
        return rec;
    }

    /// <summary>A gravacao x86-64 que o nucleo leu na ultima pausa do programa ao vivo (flow_x64_pause/stop).</summary>
    public static async Task<FlowRecording> FromLive(Backend backend)
    {
        var rec = new FlowRecording(backend, "") { IsLive = true };
        var st = await backend.Call("flow_status") as JsonObject ?? throw new InvalidOperationException("flow_status sem resposta");
        await rec.Load(st);
        return rec;
    }

    private async Task Load(JsonObject st)
    {
        var rec = this;
        var backend = _backend;
        rec.Machine = S(st["machine"]);
        rec.Program = S(st["program"]);
        rec.Root = S(st["root"]);
        rec.ReadStatus(st);
        if (await backend.Call("flow_view") is JsonObject view) rec.ViewText = view["view"]?.GetValue<string>();
        if (await backend.Call("flow_sources") is JsonObject src)
            foreach (var s in src["sources"]?.AsArray() ?? []) rec.Sources.Add(S(s));
        if (await backend.Call("flow_symbols") is JsonObject sym)
            foreach (var s in sym["symbols"]?.AsArray() ?? [])
                rec.Symbols.Add(new SymbolInfo(S(s!["name"]), L(s["addr"]), L(s["size"]), L(s["writes"])));
        if (await backend.Call("flow_facts") is JsonObject facts)
            foreach (var f in facts["facts"]?.AsArray() ?? [])
            {
                string name = S(f!["symbol"]);
                if (!rec.Facts.TryGetValue(name, out var set)) rec.Facts[name] = set = [];
                foreach (var flag in f["flags"]?.AsArray() ?? []) set.Add(S(flag));
            }
        try
        {
            if (await backend.Call("flow_outside") is JsonObject outs)
                foreach (var o in outs["outside"]?.AsArray() ?? [])
                    rec.Outside.Add(new OutsideInfo(L(o!["addr"]), L(o["size"]), L(o["tick"]), L(o["since"]),
                        o["since_start"]?.GetValue<bool>() == true, o["symbol"]?.GetValue<string>()));
        }
        catch (BackendException) { }    // nucleo anterior a FX4b2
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
        await rec.SetFrameMarker(rec.RecordedFrame ?? rec.SuggestedFrame);
        await rec.LoadCompareInfo();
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
        RecordedFrame = st["frame_addr"] is JsonNode f ? f.GetValue<long>() : null;
        FirstFrame = L(st["first_frame"]);
        Captures = L(st["captures"]);
        MemoryStart = L(st["memory_start"]);
        MemorySize = L(st["memory_size"]);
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

    /// <summary>O arquivo onde a gravacao esta guardada (o aberto, ou o ultimo Salvar…), ou null.</summary>
    public string? FileOnDisk => SavedPath ?? (IsLive || FilePathOpened.Length == 0 ? null : FilePathOpened);

    /// <summary>Troca o marcador de frame da propria gravacao (flow_set_frame): frames, numeros e o arquivo aberto (ou o
    /// salvo por ultimo) passam a usa-lo — reabrir mostra o mesmo; as capturas da janela continuam nos mesmos pontos.
    /// `addr` ou `file`+`line` (linha de rotulo = a instrucao abaixo). Devolve o arquivo atualizado (null = so nesta
    /// janela: gravacao ainda nao salva). Com o programa ainda rodando (pausado) o nucleo recusa: a troca fica so na
    /// janela, como antes (BackendException).</summary>
    public async Task<string?> ChangeFrameMarker(long? addr, string? file = null, int line = 0)
    {
        string? disk = FileOnDisk;
        bool inOpenFile = disk != null && SavedPath == null;   // o nucleo regrava o arquivo aberto
        object args = file != null ? new { file, line, save = inOpenFile } : new { addr, save = inOpenFile };
        var st = await _backend.Call("flow_set_frame", args) as JsonObject ?? throw new InvalidOperationException("flow_set_frame sem resposta");
        ReadStatus(st);
        await SetFrameMarker(RecordedFrame);
        if (disk != null && !inOpenFile) await Save(disk);   // gravacao ao vivo salva antes: o mesmo arquivo
        return disk;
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

    /// <summary>A captura da janela no tick (x86-64), reduzida para caber em maxWidth x maxHeight.</summary>
    public async Task<JsonObject?> Capture(long tick, int maxWidth, int maxHeight) =>
        await _backend.Call("flow_screen", new { tick, pixels = true, max_width = maxWidth, max_height = maxHeight }) as JsonObject;

    /// <summary>As escritas do diario perto do tick (painel de dados): ate `each` antes (o tick incluido) e `each`
    /// depois, procurando numa janela que cresce ate achar ou cobrir a gravacao.</summary>
    public async Task<(List<DataWrite> Before, List<DataWrite> After)> WritesAround(long tick, int each)
    {
        var before = new List<DataWrite>();
        var after = new List<DataWrite>();
        for (long window = 2048; ; window *= 8)
        {
            long from = Math.Max(BaseTick, tick - window), to = Math.Min(NowTick, tick + window);
            before.Clear();
            after.Clear();
            if (await _backend.Call("flow_writes", new { from, to, limit = 0 }) is JsonObject o)
                foreach (var w in o["writes"]?.AsArray() ?? [])
                {
                    var d = new DataWrite(L(w!["tick"]), L(w["addr"]), w["size"]?.GetValue<int>() ?? 0, S(w["hex"]), S(w["src"]), S(w["text"]), S(w["origin"]));
                    (d.Tick < tick ? before : after).Add(d);
                }
            bool covered = from == BaseTick && to == NowTick;
            if ((before.Count >= each || from == BaseTick) && (after.Count >= each || to == NowTick) || covered || window > 1L << 40) break;
        }
        return (before.Skip(Math.Max(0, before.Count - each)).ToList(), after.Take(each).ToList());
    }

    private static bool Overlaps(OutsideInfo o, SymbolInfo v) => o.Addr < v.Addr + Math.Max(1, v.Size) && v.Addr < o.Addr + o.Size;

    /// <summary>Alguma pausa achou a variavel escrita fora do codigo do projeto.</summary>
    public bool HasOutside(SymbolInfo v) => Outside.Any(o => Overlaps(o, v));

    /// <summary>A escrita fora do projeto cujo intervalo contem o tick: ali o valor mostrado pode ser o antigo.</summary>
    public OutsideInfo? StaleAt(SymbolInfo v, long tick) => Outside.FirstOrDefault(o => Overlaps(o, v) && o.Since <= tick && tick < o.Tick);

    public const string OutsideTitle = "escrita fora do código do projeto";
    public const string OutsideExact = "Escritas de DLLs, da CRT e de outras threads não entram no diário: o valor só é exato no ponto pausado ao vivo.";

    /// <summary>Linhas do cartao ULTIMA ESCRITA para o "outside" de flow_last_write: (texto, nivel) com nivel 0 =
    /// aviso, 1 = escritor, 2 = detalhe.</summary>
    public static List<(string Text, int Level)> OutsideLines(JsonObject outside, long baseTick)
    {
        var pt = CultureInfo.GetCultureInfo("pt-BR");
        string N(long t) => (t - baseTick).ToString("N0", pt);
        bool written = outside["written"]?.GetValue<bool>() == true;
        long since = L(outside["since"]), tick = L(outside["tick"]);
        bool start = outside["since_start"]?.GetValue<bool>() == true;
        var lines = new List<(string, int)>();
        if (!written)   // escrita pelo programa aqui: a de fora veio depois, antes da pausa
            lines.Add(("⚠  pode estar desatualizado: escrita fora do código do projeto", 0));
        lines.Add((start ? $"feita antes da pausa na instrução {N(tick)} (o anel não guarda o começo)"
                         : $"feita entre a instrução {N(since)} e a pausa na instrução {N(tick)}", 2));
        var writers = outside["writers"]?.AsArray() ?? [];
        foreach (var w in writers.Take(3))
        {
            string lib = S(w!["library"]);
            lines.Add(($"possível escritor: {S(w["src"])} · {S(w["text"])}{(lib.Length > 0 ? $" ({lib})" : "")}", 1));
            string symbol = S(w["symbol"]);
            string why = S(w["kind"]) == "call"
                ? $"chamada para fora do projeto que recebe o endereço de {symbol}"
                : symbol.Length > 0 ? $"instrução cuja escrita em {symbol} o diário não vê" : "instrução cuja escrita o diário não vê (endereço calculado)";
            long passes = L(w["passes"]);
            lines.Add(($"{why} · {passes.ToString("N0", pt)} {(passes == 1 ? "execução" : "execuções")} no intervalo", 2));
        }
        if (writers.Count == 0)
            lines.Add(("nenhuma chamada para fora do projeto que recebe o endereço rodou nesse intervalo: CRT, sistema ou outra thread", 2));
        lines.Add((OutsideExact, 2));
        return lines;
    }

    /// <summary>O simbolo que contem o endereco (o mais proximo antes dele dentro do tamanho), com o deslocamento.</summary>
    public string NameOf(long addr)
    {
        SymbolInfo? best = null;
        foreach (var s in Symbols)
            if (s.Addr <= addr && (best == null || s.Addr > best.Addr)) best = s;
        if (best == null || addr >= best.Addr + Math.Max(1, best.Size)) return $"0x{addr:X}";
        return addr == best.Addr ? best.Name : $"{best.Name}+{addr - best.Addr}";
    }

    /// <summary>Numero do frame mostrado: x86-64 com o marcador gravado conta como o programa (o das capturas).</summary>
    public long DisplayFrame(long tick)
    {
        int n = FrameNumber(tick);
        return IsX64 && FrameAddr != null && FrameAddr == RecordedFrame ? FirstFrame + n - 1 : n;
    }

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

    /// <summary>O ultimo arquivo em que esta gravacao foi salva (Salvar…), ou null.</summary>
    public string? SavedPath { get; private set; }

    /// <summary>Onde a gravacao esta, para o titulo e o cartao: o arquivo (o salvo por ultimo) ou "não salva".</summary>
    public string WhereText => SavedPath != null ? Path.GetFileName(SavedPath) : IsLive ? "não salva" : Path.GetFileName(FilePathOpened);

    /// <summary>Estado da janela guardado com a gravacao (pedaco VIEW do .tflow: fixados e overlay, FX4e), ou null.</summary>
    public string? ViewText { get; set; }

    public async Task Save(string path)
    {
        if (ViewText != null) await _backend.Call("flow_save", new { path, view = ViewText });
        else await _backend.Call("flow_save", new { path });
        SavedPath = path;
    }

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
    public List<SymbolInfo> DefaultVariables(int max)
    {
        // sem fatos estaticos (x86-64 gravado sem achar o projeto): as variaveis que o codigo do projeto escreveu
        var pick = Facts.Count > 0 ? Symbols.Where(s => Facts.ContainsKey(s.Name)) : Symbols.Where(s => s.Writes > 0);
        return pick.OrderBy(s => s.Addr).ThenBy(s => s.Name, StringComparer.Ordinal).Take(max)
            .Select(s => s with { Size = Math.Clamp(s.Size, 1, 64) }).ToList();
    }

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
