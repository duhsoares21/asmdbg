using System.Globalization;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>X4: depuracao DOS que so o emulador proprio permite: voltar no tempo, watchpoints de
/// escrita/leitura (inclusive escritas do BIOS/DOS), breakpoint em interrupcao e historico de instrucoes.</summary>
public sealed partial class MainForm
{
    private readonly NeonGrid _dosHist = new() { Dock = DockStyle.Fill };
    private readonly NeonGrid _dosItems = new() { Dock = DockStyle.Fill };
    private readonly TextBox _intBox = new() { Width = 140 };
    private readonly TextBox _watchBox = new() { Width = 200 };
    private Label _dosHistTitle = null!;
    private TabItem _tabDos = null!;

    private Control BuildDosDebugTab()
    {
        var host = new Panel { BackColor = Theme.Panel };
        var bar = new FlowLayoutPanel
        {
            Dock = DockStyle.Top, AutoSize = true, BackColor = Theme.Panel, WrapContents = false,
            Padding = new Padding(Theme.S(8), Theme.S(6), Theme.S(8), Theme.S(2)),
        };
        Label L(string t) => new() { Text = t, AutoSize = true, ForeColor = Theme.Mut, Font = Theme.UiSmall, Margin = new Padding(Theme.S(3), Theme.S(9), Theme.S(6), 0) };
        var addInt = new NeonButton("✚", "Parar no INT");
        var watchW = new NeonButton("⌖", "Escrita");
        var watchR = new NeonButton("◉", "Leitura");
        var remove = new NeonButton("✕", "Remover");
        addInt.Click += async (_, _) => await Guard(AddIntBreak);
        watchW.Click += async (_, _) => await Guard(() => AddDosWatch("write"));
        watchR.Click += async (_, _) => await Guard(() => AddDosWatch("read"));
        remove.Click += async (_, _) => await Guard(RemoveDosItem);
        _intBox.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; await Guard(AddIntBreak); } };
        _watchBox.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; await Guard(() => AddDosWatch("write")); } };
        bar.Controls.AddRange([L("Interrupção (ex.: 21h ou 21h 09h):"), new Field(_intBox, Theme.S(140)), addInt,
            L("   Vigiar (símbolo, 0xB8000 ou B800:0000, ,tamanho):"), new Field(_watchBox, Theme.S(200)), watchW, watchR, remove]);

        _dosHist.AddColumn("", 24);
        _dosHist.AddColumn("Endereço", 110);
        _dosHist.AddColumn("Instrução", 300, flex: true);
        _dosHist.AddColumn("Fonte", 150);
        _dosHist.Painter = PaintAsmCell;
        _dosHist.ItemActivate += async (_, _) =>
        {
            if (_dosHist.SelectedRow?.Tag is (string p, int l)) await Guard(() => OpenFile(p, l, mark: true));
        };
        _dosItems.AddColumn("Tipo", 140);
        _dosItems.AddColumn("O quê", 150, flex: true);
        _dosItems.AddColumn("Onde", 150);
        _dosItems.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Delete) await Guard(RemoveDosItem); };

        _dosHistTitle = new Label { Dock = DockStyle.Top, Height = Theme.S(22), ForeColor = Theme.Mut, Font = Theme.UiSmall, Text = "Histórico: últimas instruções executadas (a de baixo é a mais recente)" };
        var left = new Panel { Dock = DockStyle.Fill, BackColor = Theme.Panel, Padding = new Padding(Theme.S(8), 0, Theme.S(4), Theme.S(4)) };
        left.Controls.Add(_dosHist);
        left.Controls.Add(_dosHistTitle);
        var right = new Panel { Dock = DockStyle.Right, Width = Theme.S(460), BackColor = Theme.Panel, Padding = new Padding(Theme.S(4), 0, Theme.S(8), Theme.S(4)) };
        right.Controls.Add(_dosItems);
        right.Controls.Add(new Label { Dock = DockStyle.Top, Height = Theme.S(22), ForeColor = Theme.Mut, Font = Theme.UiSmall, Text = "Watchpoints e breakpoints de interrupção (Del remove)" });
        host.Controls.Add(left);
        host.Controls.Add(right);
        host.Controls.Add(bar);
        return host;
    }

    /// <summary>"21h", "0x21", "21", "21h 09h", "21h,AH=09h", "21/9" -> (INT, AH ou null). Numeros em hexa.</summary>
    internal static (int Int, int? Ah)? ParseIntBreak(string text)
    {
        var m = Regex.Match(text.Trim(), @"^(?:int\s*)?(?:0x)?([0-9a-f]{1,2})h?(?:\s*[,/ ]\s*(?:ah\s*=?\s*)?(?:0x)?([0-9a-f]{1,2})h?)?$", RegexOptions.IgnoreCase);
        if (!m.Success) return null;
        int n = int.Parse(m.Groups[1].Value, NumberStyles.HexNumber);
        int? ah = m.Groups[2].Success ? int.Parse(m.Groups[2].Value, NumberStyles.HexNumber) : null;
        return (n, ah);
    }

    private async Task AddIntBreak()
    {
        if (_backend == null) return;
        var p = ParseIntBreak(_intBox.Text);
        if (p == null) { SetState("interrupção: use 21h ou 21h 09h (INT e AH em hexa)"); return; }
        await _backend.Call("int_break", new { @int = p.Value.Int, ah = p.Value.Ah });
        Log($"[asmdbg] breakpoint de interrupção: {IntText(p.Value.Int, p.Value.Ah)}");
        _intBox.Clear();
        await RefreshDosDebug();
    }

    private static string IntText(int n, int? ah) => $"INT {n:X2}h" + (ah is int a ? $" com AH={a:X2}h" : "");

    private async Task AddDosWatch(string kind)
    {
        if (_backend == null || string.IsNullOrWhiteSpace(_watchBox.Text)) return;
        var res = await _backend.Call("watch", new { symbol = _watchBox.Text.Trim(), kind }) as JsonObject;
        Log($"[asmdbg] watchpoint {res?["number"]}: {res?["expr"]}");
        _watchBox.Clear();
        await RefreshDosDebug();
    }

    private async Task RemoveDosItem()
    {
        if (_backend == null || _dosItems.SelectedRow?.Tag is not (string kind, string id)) return;
        await _backend.Call(kind == "int" ? "int_break_del" : "watch_del", new { id });
        await RefreshDosDebug();
    }

    /// <summary>Atualiza a aba DOS: historico (com o programa parado) e a lista de watches/INT.</summary>
    private async Task RefreshDosDebug()
    {
        if (_backend == null || !IsComProject) return;
        if (await _backend.Call("dos_debug_list") is JsonObject lst) ShowDosItems(lst);
        if (await _backend.Call("history", new { limit = 200 }) is JsonObject h) ShowDosHistory(h);
    }

    internal void ShowDosItems(JsonObject lst)
    {
        var rows = new List<GridRow>();
        foreach (var b in lst["int_breaks"]?.AsArray() ?? [])
        {
            int n = b!["int"]!.GetValue<int>();
            int? ah = b["ah"] is JsonNode a ? a.GetValue<int>() : null;
            rows.Add(new GridRow("INT", IntText(n, ah), "antes do INT") { Tag = ("int", b["id"]!.GetValue<string>()) });
        }
        foreach (var w in lst["watches"]?.AsArray() ?? [])
        {
            string kind = w!["kind"]?.GetValue<string>() switch { "read" => "leitura", "access" => "acesso", _ => "escrita" };
            rows.Add(new GridRow("watch · " + kind, w["expr"]!.GetValue<string>(), w["where"]?.GetValue<string>() ?? "") { Tag = ("watch", w["id"]!.GetValue<string>()) });
        }
        _dosItems.SetRows(rows);
    }

    internal void ShowDosHistory(JsonObject h)
    {
        var items = h["items"]?.AsArray() ?? [];
        var rows = new List<GridRow>();
        int k = 0;
        foreach (var it in items)
        {
            k++;
            bool last = k == items.Count;
            var row = new GridRow(last ? "◂" : "", it!["seg_off"]!.GetValue<string>(), it["text"]!.GetValue<string>(), it["src"]?.GetValue<string>() ?? "")
            {
                Current = last,
                Fore = last ? null : Theme.Ink,
            };
            if (it["file"] is JsonNode f && it["line"] is JsonNode l) row.Tag = (f.GetValue<string>(), l.GetValue<int>());
            rows.Add(row);
        }
        _dosHist.SetRows(rows);
        if (rows.Count > 0) _dosHist.EnsureVisible(rows.Count - 1);
        int size = h["size"]?.GetValue<int>() ?? 0, cap = h["capacity"]?.GetValue<int>() ?? 0;
        _dosHistTitle.Text = size == 0
            ? "Histórico: aparece quando o programa DOS para (breakpoint, passo, watchpoint)"
            : $"Histórico: {size.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))} de {cap.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))} instruções guardadas para voltar no tempo (a de baixo é a mais recente)";
    }

    /// <summary>Voltar no tempo (DOS): stepi = uma instrucao, line = uma linha, cont = ate o breakpoint
    /// ou a ultima escrita num watchpoint.</summary>
    private async Task Back(string what)
    {
        if (_backend == null || !IsComProject || !_stopped || _busy) return;
        _busy = true;
        UpdateButtons();
        try
        {
            var res = await _backend.Call("back", new { what }) as JsonObject;
            HandleStop(res);
        }
        finally
        {
            await RefreshDosScreen(final: true);
            _busy = false;
            UpdateButtons();
        }
    }
}
