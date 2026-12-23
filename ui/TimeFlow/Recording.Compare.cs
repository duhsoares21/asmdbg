using System.Globalization;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace TimeFlow;

/// <summary>Ponto marcado pelo usuario na gravacao (flow_mark): as marcas dividem a gravacao em trechos.</summary>
public sealed record MarkInfo(long Tick, string Label);

/// <summary>Um trecho que pode ser A ou B: de From ate antes de To.</summary>
public sealed record Stretch(long From, long To, string Name);

/// <summary>Funcao que entrou mais de uma vez: candidata a alinhar A e B (cada entrada comeca um trecho).</summary>
public sealed record CandidateInfo(string Function, long Addr, long Entries);

/// <summary>Bloco do projeto como um trecho o executou (flow_compare_at).</summary>
public sealed record StepInfo(long Tick, long End, long Start, string? File, int? Line, int? LastLine, string Src, string Function);

/// <summary>Coluna do alinhamento: o mesmo bloco em A e B, ou so um deles (o outro null).</summary>
public sealed record CompareColumn(StepInfo? A, StepInfo? B);

public sealed record CompareAtInfo(long Tick, long OtherTick, List<CompareColumn> Columns, int? Current);

public sealed record WriteInfo(long Tick, string Src, string Text, string Origin, string Hex);

public sealed record DivergenceSide(long Tick, string Hex, bool Written, WriteInfo? LastWrite);

/// <summary>Onde um lado escreveu (Symbol+Offset; Symbol null = fora das variaveis conhecidas).</summary>
public sealed record MovedSide(long Tick, long Addr, string? Symbol, long Offset, string Hex)
{
    public string Place => Symbol == null ? $"0x{Addr:X}" : Offset == 0 ? Symbol : $"{Symbol}+{Offset}";
}

/// <summary>A mesma instrucao, no mesmo ponto de A e B, com o endereco tirado da variavel divergente, escreveu em
/// lugares diferentes (ex.: no elemento certo em A, noutro em B).</summary>
public sealed record MovedInfo(string Src, string Text, string Function, MovedSide A, MovedSide B);

/// <summary>Divergencia que pode causar erro: mesmo ponto, valores diferentes, e a analise estatica diz que o
/// valor e usado como indice/endereco/condicao sem ter sido escrito antes no trecho.</summary>
public sealed record DivergenceInfo(string Symbol, long Addr, string Src, string Text, string Function, List<string> Uses,
    DivergenceSide A, DivergenceSide B, int? Only, MovedInfo? Moved = null);

/// <summary>Trecho de codigo que so um lado executou (Side = "a" ou "b") e o que ele escreveu.</summary>
public sealed record OnlyInfo(string Side, long From, long To, string? File, int? Line, int? LastLine, string Src, string Function,
    List<(string Symbol, string Hex)> Writes);

/// <summary>Variavel que diferiu sem risco (sem uso como indice/endereco/condicao, ou reescrita no trecho).</summary>
public sealed record HiddenInfo(string Symbol, string Src, string Function, string HexA, string HexB);

public sealed class CompareResult
{
    public required Stretch A { get; init; }
    public required Stretch B { get; init; }
    public required string Align { get; init; }
    /// <summary>Ate onde o nucleo alinhou cada trecho (o To do trecho, ou antes dele se o trecho foi cortado no limite de
    /// pedacos): dentro disso o fluxo mostra A e B lado a lado; depois, e fora dos trechos, o fluxo normal.</summary>
    public long AlignedToA { get; init; }
    public long AlignedToB { get; init; }
    public long StepsA { get; init; }
    public long StepsB { get; init; }
    public bool Truncated { get; init; }
    public List<DivergenceInfo> Divergences { get; } = [];
    public List<OnlyInfo> Only { get; } = [];
    public int OnlyCount { get; set; }
    public List<HiddenInfo> Hidden { get; } = [];
    public int HiddenCount { get; set; }
    public Dictionary<(string File, int Line), long> HitsA { get; set; } = [];
    public Dictionary<(string File, int Line), long> HitsB { get; set; } = [];

    public Stretch Of(char side) => side == 'b' ? B : A;

    public long AlignedTo(char side) => side == 'b' ? AlignedToB : AlignedToA;

    /// <summary>O lado cuja parte alinhada contem o tick ('a' ou 'b'), ou null fora de A e B (fluxo normal).</summary>
    public char? SideAt(long tick) =>
        tick >= A.From && tick < AlignedToA ? 'a' : tick >= B.From && tick < AlignedToB ? 'b' : null;
}

public sealed partial class FlowRecording
{
    public List<MarkInfo> Marks { get; } = [];
    public List<CandidateInfo> Candidates { get; } = [];
    public long? SuggestedAlign { get; private set; }

    private async Task LoadCompareInfo()
    {
        if (await _backend.Call("flow_marks") is JsonObject m) ReadMarks(m);
        if (await _backend.Call("flow_segments") is JsonObject s)
        {
            foreach (var c in s["candidates"]?.AsArray() ?? [])
                Candidates.Add(new CandidateInfo(S(c!["function"]), L(c["addr"]), L(c["entries"])));
            SuggestedAlign = s["suggested"] is JsonNode sug ? sug.GetValue<long>() : null;
        }
    }

    private void ReadMarks(JsonObject res)
    {
        Marks.Clear();
        foreach (var k in res["marks"]?.AsArray() ?? []) Marks.Add(new MarkInfo(L(k!["tick"]), S(k["label"])));
    }

    public async Task Mark(long tick, string label)
    {
        if (await _backend.Call("flow_mark", new { tick, label }) is JsonObject res) ReadMarks(res);
    }

    public async Task Unmark(long tick)
    {
        if (await _backend.Call("flow_unmark", new { tick }) is JsonObject res) ReadMarks(res);
    }

    private bool _alignAsked;

    /// <summary>Pergunta ao nucleo a funcao de alinhamento (flow_suggest_align): entre as que entraram menos vezes, a primeira
    /// cuja comparacao das duas primeiras entradas mostra uma escrita desviada; senao, a primeira. Pergunta uma vez por gravacao
    /// (custa uma comparacao curta por candidata).</summary>
    public async Task<long?> SuggestAlign()
    {
        if (_alignAsked) return SuggestedAlign;
        _alignAsked = true;
        try
        {
            if (await _backend.Call("flow_suggest_align") is JsonObject res && res["addr"] is JsonValue v && v.TryGetValue<long>(out long addr))
                SuggestedAlign = addr;
        }
        catch (BackendException) { }     // fica a sugestao do flow_segments (menos entradas)
        return SuggestedAlign;
    }

    /// <summary>Os trechos de uma funcao de alinhamento: cada entrada nela ate a proxima (a ultima, ate o fim).</summary>
    public async Task<List<Stretch>> Entries(long addr)
    {
        var list = new List<Stretch>();
        if (await _backend.Call("flow_segments", new { addr }) is JsonObject res)
        {
            int n = 0;
            foreach (var s in res["segments"]?.AsArray() ?? [])
                list.Add(new Stretch(L(s!["from"]), L(s["to"]), $"{++n}ª entrada"));
        }
        return list;
    }

    /// <summary>Trechos entre marcas: de cada marca ate a proxima (a ultima, ate o fim da gravacao).</summary>
    public static List<Stretch> MarkStretches(IReadOnlyList<MarkInfo> marks, long now)
    {
        var list = new List<Stretch>();
        for (int i = 0; i < marks.Count; i++)
        {
            long to = i + 1 < marks.Count ? marks[i + 1].Tick : now;
            if (to <= marks[i].Tick) continue;
            string name = marks[i].Label.Length > 0 ? marks[i].Label : $"marca {i + 1}";
            list.Add(new Stretch(marks[i].Tick, to, "⚑ " + name));
        }
        return list;
    }

    public async Task<Dictionary<(string File, int Line), long>> HitsIn(long from, long to)
    {
        var hits = new Dictionary<(string File, int Line), long>();
        if (await _backend.Call("flow_hits", new { from, to }) is JsonObject res)
            foreach (var h in res["lines"]?.AsArray() ?? [])
                hits[(S(h!["file"]), h["line"]!.GetValue<int>())] = L(h["count"]);
        return hits;
    }

    private static WriteInfo? Write(JsonNode? w) =>
        w is JsonObject o ? new WriteInfo(L(o["tick"]), S(o["src"]), S(o["text"]), S(o["origin"]), S(o["hex"])) : null;

    private static MovedSide MovedOf(JsonNode? n) =>
        new(L(n?["tick"]), L(n?["addr"]), n?["symbol"]?.GetValue<string>(), L(n?["offset"]), S(n?["hex"]));

    private static MovedInfo? Moved(JsonNode? n) =>
        n is JsonObject m ? new MovedInfo(S(m["src"]), S(m["text"]), S(m["function"]), MovedOf(m["a"]), MovedOf(m["b"])) : null;

    private static DivergenceSide Side(JsonNode? n) =>
        new(L(n?["tick"]), S(n?["hex"]), n?["written"]?.GetValue<bool>() == true, Write(n?["last_write"]));

    /// <summary>Maximo de pedacos lidos por trecho no flow_compare (null = o do nucleo; os testes baixam para cortar).</summary>
    public int? CompareMaxRuns { get; set; }

    public async Task<CompareResult> Compare(Stretch a, Stretch b, string align)
    {
        object args = CompareMaxRuns is int max
            ? new { a = new { from = a.From, to = a.To }, b = new { from = b.From, to = b.To }, max_runs = max }
            : new { a = new { from = a.From, to = a.To }, b = new { from = b.From, to = b.To } };
        var o = await _backend.Call("flow_compare", args) as JsonObject ?? throw new InvalidOperationException("flow_compare sem resposta");
        long AlignedTo(string side, Stretch s) => o["aligned"]?[side]?["to"] is JsonNode t ? Math.Clamp(t.GetValue<long>(), s.From, s.To) : s.To;
        var res = new CompareResult
        {
            A = a, B = b, Align = align, StepsA = L(o["steps"]?["a"]), StepsB = L(o["steps"]?["b"]),
            AlignedToA = AlignedTo("a", a), AlignedToB = AlignedTo("b", b),
            Truncated = o["truncated"]?.GetValue<bool>() == true,
            OnlyCount = (int)L(o["only_count"]), HiddenCount = (int)L(o["hidden_count"]),
        };
        foreach (var d in o["divergences"]?.AsArray() ?? [])
            res.Divergences.Add(new DivergenceInfo(S(d!["symbol"]), L(d["addr"]), S(d["src"]), S(d["text"]), S(d["function"]),
                (d["uses"]?.AsArray() ?? []).Select(S).ToList(), Side(d["a"]), Side(d["b"]), I(d["only"]), Moved(d["moved"])));
        foreach (var x in o["only"]?.AsArray() ?? [])
            res.Only.Add(new OnlyInfo(S(x!["side"]), L(x["from"]), L(x["to"]), x["file"]?.GetValue<string>(), I(x["line"]),
                I(x["last_line"]), S(x["src"]), S(x["function"]),
                (x["writes"]?.AsArray() ?? []).Select(w => (S(w!["symbol"]), S(w["hex"]))).ToList()));
        foreach (var h in o["hidden"]?.AsArray() ?? [])
            res.Hidden.Add(new HiddenInfo(S(h!["symbol"]), S(h["src"]), S(h["function"]), S(h["a"]?["hex"]), S(h["b"]?["hex"])));
        res.HitsA = await HitsIn(a.From, a.To);
        res.HitsB = await HitsIn(b.From, b.To);
        return res;
    }

    private static StepInfo? Step(JsonNode? n) =>
        n is JsonObject s ? new StepInfo(L(s["tick"]), L(s["end"]), L(s["start"]), s["file"]?.GetValue<string>(), I(s["line"]),
            I(s["last_line"]), S(s["src"]), S(s["function"])) : null;

    public async Task<CompareAtInfo> CompareAt(char side, long tick, int around)
    {
        var o = await _backend.Call("flow_compare_at", new { side = side.ToString(), tick, around }) as JsonObject
                ?? throw new InvalidOperationException("flow_compare_at sem resposta");
        var cols = (o["columns"]?.AsArray() ?? []).Select(c => new CompareColumn(Step(c!["a"]), Step(c["b"]))).ToList();
        return new CompareAtInfo(L(o["tick"]), L(o["other_tick"]), cols, I(o["current"]));
    }

    /// <summary>"indice", "endereco", "condicao de laco"... para o texto da divergencia.</summary>
    public static string UsesText(IEnumerable<string> uses)
    {
        var set = uses.ToHashSet();
        var parts = new List<string>();
        if (set.Contains("index")) parts.Add("como índice");
        if (set.Contains("pointer")) parts.Add("como endereço");
        if (set.Contains("condition")) parts.Add(set.Contains("loop") ? "como condição de laço" : "como condição de desvio");
        return parts.Count switch
        {
            0 => "",
            1 => parts[0],
            _ => string.Join(", ", parts.Take(parts.Count - 1)) + " e " + parts[^1],
        };
    }

    public static string Count(long n) => n.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"));
}
