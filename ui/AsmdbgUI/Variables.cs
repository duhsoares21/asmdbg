using System.Globalization;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Aba Variáveis (C10b): argumentos e locais do frame escolhido na pilha de chamadas. Structs,
/// arrays e ponteiros abrem sob demanda (cada filho vem do servidor pela expressão C dele); o que estava
/// aberto continua aberto nos próximos passos dentro da mesma função, e os valores que mudaram desde a
/// parada anterior ficam em destaque. Clique direito: ver na memória com os tipos do C.</summary>
public sealed class VariablesPanel : Panel
{
    public delegate Task<JsonNode?> CallFn(string cmd, object? args);

    public const string Tip = "Argumentos e variáveis locais do C no frame escolhido na pilha de chamadas; Enter ou duplo clique abre structs, arrays e ponteiros; clique direito: ver na memória";
    public const string IdleText = "As variáveis do C aparecem aqui quando o programa para (breakpoint, passo ou crash).";

    public sealed class Node
    {
        public string Name = "", Expr = "", Type = "", Value = "";
        public bool IsArg, CanExpand, Expanded, Changed;
        public int Depth;
        public List<Node> Children = [];
        public int Hidden;   // filhos que o servidor nao mandou (arrays grandes)
    }

    private readonly Func<CallFn?> _call;
    private readonly Label _header = new() { Dock = DockStyle.Top, AutoSize = false, ForeColor = Theme.Mut, Font = Theme.UiSmall, TextAlign = ContentAlignment.MiddleLeft };
    private List<Node> _roots = [];

    /// <summary>O que se lembra de cada função: o que estava aberto e os valores da última vez.</summary>
    private sealed class Remembered
    {
        public readonly HashSet<string> Expanded = [];
        public Dictionary<string, string> Values = [];
    }
    private readonly Dictionary<string, Remembered> _remembered = [];
    private Remembered _now = new();
    private Dictionary<string, string> _previous = [];

    public NeonGrid Grid { get; } = new() { Dock = DockStyle.Fill };
    public int Frame { get; private set; }
    public string HeaderText => _header.Text;
    public IReadOnlyList<Node> Roots => _roots;
    /// <summary>Pedido de "ver na memória": expressão C e frame.</summary>
    public event Action<string, int>? ShowInMemory;
    public event Action<Exception>? Failed;

    public VariablesPanel(Func<CallFn?> call)
    {
        _call = call;
        BackColor = Theme.Panel;
        _header.Height = Theme.S(26);
        _header.Padding = new Padding(Theme.S(10), 0, 0, 0);
        _header.Text = IdleText;
        Grid.AddColumn("Nome", 200);
        Grid.AddColumn("Tipo", 150);
        Grid.AddColumn("Valor", 400, flex: true);
        Grid.ItemActivate += async (_, _) => await Run(() => Grid.SelectedRow?.Tag is Node n ? Toggle(n) : Task.CompletedTask);
        Grid.MouseUp += (_, e) =>
        {
            if (e.Button == MouseButtons.Right && e.Y >= NeonGrid.HeaderH && Grid.SelectedRow?.Tag is Node n) ShowMenu(n, e.Location);
        };
        Controls.Add(Grid);
        Controls.Add(_header);
    }

    private async Task Run(Func<Task> act)
    {
        try { await act(); }
        catch (Exception ex) { Failed?.Invoke(ex); }
    }

    /// <summary>Sem programa parado (ou programa DOS): lista vazia com o aviso.</summary>
    public void Clear(string note)
    {
        _roots = [];
        _remembered.Clear();
        _header.Text = note;
        Grid.Clear();
    }

    /// <summary>Lê as variáveis do frame e reabre o que estava aberto.</summary>
    public async Task Load(int frame)
    {
        if (_call() is not { } call) return;
        Frame = frame;
        JsonObject? res;
        try { res = await call("variables", new { frame }) as JsonObject; }
        catch (BackendException ex)
        {
            // programa ja nao esta parado, frame que sumiu...: o aviso fica no painel, nao na barra de estado
            _roots = [];
            _header.Text = ex.Message;
            Grid.Clear();
            return;
        }
        if (res == null) return;
        Apply(res);
        foreach (var n in Flatten(_roots).Where(n => n.CanExpand && _now.Expanded.Contains(n.Expr)).ToList())
            await Expand(n, call);
        Rebuild();
    }

    /// <summary>Resposta do comando variables (separado de Load para os testes).</summary>
    public void Apply(JsonObject res)
    {
        Frame = res["frame"]?.GetValue<int>() ?? 0;
        string function = res["func"]?.GetValue<string>() ?? "";
        // por funcao: trocar de frame nao destaca nada, e voltar a uma funcao reabre o que estava aberto
        if (!_remembered.TryGetValue(function, out var now)) _remembered[function] = now = new Remembered();
        _now = now;
        _previous = now.Values;
        now.Values = [];
        string where = res["where"]?.GetValue<string>() ?? "";
        string note = res["note"]?.GetValue<string>() ?? "";
        _header.Text = $"#{Frame} {(function == "" ? "??" : function)} · {where}" + (note != "" ? $" — {note}" : "");
        _roots = (res["variables"]?.AsArray() ?? []).Select(v => MakeNode((JsonObject)v!, 0)).ToList();
        Rebuild();
    }

    private Node MakeNode(JsonObject v, int depth)
    {
        var n = new Node
        {
            Name = v["name"]?.GetValue<string>() ?? "",
            Expr = v["expr"]?.GetValue<string>() ?? "",
            Type = v["type"]?.GetValue<string>() ?? "",
            Value = v["value"]?.GetValue<string>() ?? "",
            IsArg = v["arg"]?.GetValue<bool>() == true,
            CanExpand = v["expand"]?.GetValue<bool>() == true,
            Depth = depth,
        };
        if (n.Expr != "")
        {
            n.Changed = _previous.TryGetValue(n.Expr, out var before) && before != n.Value;
            _now.Values[n.Expr] = n.Value;
        }
        return n;
    }

    public async Task Toggle(Node n)
    {
        if (!n.CanExpand) return;
        if (n.Expanded)
        {
            n.Expanded = false;
            _now.Expanded.Remove(n.Expr);
        }
        else if (_call() is { } call)
            await Expand(n, call);
        Rebuild(n);
    }

    private async Task Expand(Node n, CallFn call)
    {
        var res = await call("variable", new { expr = n.Expr, frame = Frame }) as JsonObject;
        if (res == null) return;
        ApplyChildren(n, res);
        foreach (var c in n.Children.Where(c => c.CanExpand && _now.Expanded.Contains(c.Expr)).ToList())
            await Expand(c, call);
    }

    /// <summary>Resposta do comando variable para os filhos de um nó.</summary>
    public void ApplyChildren(Node n, JsonObject res)
    {
        n.Children = (res["children"]?.AsArray() ?? []).Select(c => MakeNode((JsonObject)c!, n.Depth + 1)).ToList();
        int total = res["total"]?.GetValue<int>() ?? n.Children.Count;
        n.Hidden = res["more"]?.GetValue<bool>() == true ? Math.Max(0, total - n.Children.Count) : 0;
        n.Expanded = true;
        _now.Expanded.Add(n.Expr);
    }

    private static IEnumerable<Node> Flatten(IEnumerable<Node> nodes)
    {
        foreach (var n in nodes)
        {
            yield return n;
            if (n.Expanded)
                foreach (var c in Flatten(n.Children)) yield return c;
        }
    }

    public static string NameCell(Node n) =>
        new string(' ', n.Depth * 2) + (n.CanExpand ? (n.Expanded ? "▼ " : "▶ ") : "  ") + n.Name;

    private void Rebuild(Node? keep = null)
    {
        var rows = new List<GridRow>();
        void Add(Node n)
        {
            rows.Add(new GridRow(NameCell(n), n.Type, n.Value)
            {
                Tag = n,
                CellFore = [n.IsArg ? Theme.Acc2 : null, Theme.Mut, n.Changed ? Theme.Acc : null],
            });
            if (!n.Expanded) return;
            foreach (var c in n.Children) Add(c);
            if (n.Hidden > 0)
                rows.Add(new GridRow(new string(' ', (n.Depth + 1) * 2) + $"  … mais {n.Hidden}", "", "veja o resto na aba Memória") { Fore = Theme.Mut });
        }
        foreach (var n in _roots) Add(n);
        Grid.SetRows(rows);
        if (keep != null) Grid.SelectedIndex = rows.FindIndex(r => r.Tag == keep);
    }

    private void ShowMenu(Node n, Point at)
    {
        var menu = Theme.MakeMenu();
        var memory = new ToolStripMenuItem("Ver na memória (tipos do C)") { Enabled = n.Expr != "" };
        memory.Click += (_, _) => ShowInMemory?.Invoke(n.Expr, Frame);
        var copy = new ToolStripMenuItem("Copiar valor");
        copy.Click += (_, _) => { if (n.Value != "") Clipboard.SetText(n.Value); };
        var copyExpr = new ToolStripMenuItem("Copiar expressão") { Enabled = n.Expr != "" };
        copyExpr.Click += (_, _) => Clipboard.SetText(n.Expr);
        menu.Items.AddRange([memory, copy, copyExpr]);
        menu.Show(Grid, at);
    }

    /// <summary>Memória tipada: cabeçalho e um campo por linha (deslocamento no bloco, nome, tipo, valor);
    /// o dump hexadecimal do bloco vem depois, pela aba Memória.</summary>
    public static List<string> TypedMemoryLines(JsonObject res)
    {
        static string Hex(long v) => "0x" + v.ToString("x12", CultureInfo.InvariantCulture);
        string expr = res["expr"]?.GetValue<string>() ?? "";
        string type = res["type"]?.GetValue<string>() ?? "";
        var lines = new List<string>();
        string where = res["addr"] is JsonNode a ? $" @ {Hex(a.GetValue<long>())}" : "";
        string size = res["size"] is JsonNode s ? $", {s.GetValue<long>()} bytes" : "";
        lines.Add($"{expr}: {type}{where}{size}");
        if (res["value"]?.GetValue<string>() is { Length: > 0 } value && value != "{...}" && !value.StartsWith('['))
            lines.Add($"  valor: {value}");
        if (res["block"] is JsonObject block)
        {
            long at = block["addr"]!.GetValue<long>();
            int bytes = (block["hex"]?.GetValue<string>().Length ?? 0) / 2;
            bool pointed = res["addr"] is not JsonNode own || own.GetValue<long>() != at;
            lines.Add($"  bloco: {Hex(at)}, {bytes} bytes" + (pointed ? " (o objeto apontado)" : ""));
        }
        var children = res["children"]?.AsArray() ?? [];
        if (children.Count > 0) lines.Add("");
        foreach (var c in children)
        {
            string off = c!["offset"] is JsonNode o ? "+" + o.GetValue<long>() : "?";
            string sz = c["size"] is JsonNode z ? z.GetValue<long>().ToString(CultureInfo.InvariantCulture) : "?";
            lines.Add($"  {off,-6} {c["name"]?.GetValue<string>(),-20} {c["type"]?.GetValue<string>(),-18} {sz,4}  {c["value"]?.GetValue<string>()}");
        }
        if (res["more"]?.GetValue<bool>() == true)
            lines.Add($"  … {res["total"]} filhos no total (mostrados {children.Count})");
        return lines;
    }
}
