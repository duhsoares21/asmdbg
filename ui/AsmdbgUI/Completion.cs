using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Item da lista de autocompletar.</summary>
public sealed record CompletionItem(string Label, string Insert, string Kind, string Detail);

/// <summary>Lista do autocompletar pintada com o Theme (filho do editor, abaixo do cursor).</summary>
public sealed class CompletionPopup : Control
{
    private List<CompletionItem> _items = [];
    private int _sel, _top;
    public const int MaxRows = 10;

    public CompletionPopup()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.Selectable, true);
        SetStyle(ControlStyles.Selectable, false);
        Visible = false;
        Cursor = Cursors.Hand;
    }

    public IReadOnlyList<CompletionItem> Items => _items;
    public int SelectedIndex => _sel;
    public CompletionItem? Selected => _sel >= 0 && _sel < _items.Count ? _items[_sel] : null;
    public event Action? Accepted;

    private int RowH => Theme.S(22);

    public void SetItems(List<CompletionItem> items)
    {
        _items = items;
        _sel = items.Count > 0 ? 0 : -1;
        _top = 0;
        int w = Theme.S(260);
        using (var g = CreateGraphics())
            foreach (var it in items.Take(200))
                w = Math.Max(w, Theme.S(40) + TextRenderer.MeasureText(g, it.Label, Theme.Code).Width + TextRenderer.MeasureText(g, it.Detail, Theme.UiTiny).Width);
        Size = new Size(Math.Min(w, Theme.S(720)), RowH * Math.Clamp(items.Count, 1, MaxRows) + 2);
        Invalidate();
    }

    /// <summary>Abre abaixo do cursor, ou acima se nao cabe.</summary>
    public void ShowAt(CodeView view)
    {
        var p = view.CaretPoint;
        int x = Math.Clamp(p.X - Theme.S(36), 0, Math.Max(0, view.ClientSize.Width - Width));
        int y = p.Y + 2;
        if (y + Height > view.ClientSize.Height && p.Y - view.LineHeight - Height > 0) y = p.Y - view.LineHeight - Height - 2;
        Location = new Point(x, y);
        Visible = true;
        BringToFront();
    }

    public void MoveSelection(int delta)
    {
        if (_items.Count == 0) return;
        _sel = Math.Clamp(_sel + delta, 0, _items.Count - 1);
        if (_sel < _top) _top = _sel;
        if (_sel >= _top + MaxRows) _top = _sel - MaxRows + 1;
        Invalidate();
    }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        base.OnMouseDown(e);
        int i = _top + e.Y / RowH;
        if (i < 0 || i >= _items.Count) return;
        _sel = i;
        Invalidate();
        if (e.Clicks >= 2 || e.Button == MouseButtons.Left) Accepted?.Invoke();
    }

    protected override void OnMouseWheel(MouseEventArgs e)
    {
        base.OnMouseWheel(e);
        _top = Math.Clamp(_top - Math.Sign(e.Delta) * 3, 0, Math.Max(0, _items.Count - MaxRows));
        Invalidate();
    }

    public static Color KindColor(string kind) => kind switch
    {
        "instruction" => Theme.Acc2,
        "register" => Theme.Acc,
        "label" or "function" or "local" => Theme.Lab,
        "data" or "field" or "struc" => Theme.Num,
        "equ" or "define" or "macro" => Theme.Str,
        "extern" or "lib" => Theme.Warn,
        _ => Theme.Mut,
    };

    private static string KindTag(string kind) => kind switch
    {
        "instruction" => "ins", "register" => "reg", "directive" => "dir", "label" => "lbl", "local" => "loc", "function" => "fn",
        "data" => "dat", "field" => "fld", "struc" => "str", "equ" => "equ", "define" => "def", "macro" => "mac",
        "extern" => "ext", "lib" => "lib", "keyword" => "kw", "type" => "typ", _ => kind.Length > 3 ? kind[..3] : kind,
    };

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel2);
        using var border = new Pen(Theme.Acc2);
        g.DrawRectangle(border, 0, 0, Width - 1, Height - 1);
        for (int k = 0; k < MaxRows && _top + k < _items.Count; k++)
        {
            var it = _items[_top + k];
            var r = new Rectangle(1, 1 + k * RowH, Width - 2, RowH);
            if (_top + k == _sel) { using var b = new SolidBrush(Theme.Alpha(Theme.Acc2, 0.18)); g.FillRectangle(b, r); }
            Theme.Text(g, KindTag(it.Kind), Theme.UiTiny, KindColor(it.Kind), new Rectangle(r.X + Theme.S(6), r.Y, Theme.S(28), r.Height));
            int lx = r.X + Theme.S(36);
            Theme.Text(g, it.Label, Theme.Code, Theme.Ink, new Rectangle(lx, r.Y, r.Width - lx, r.Height));
            if (it.Detail.Length > 0)
            {
                int lw = TextRenderer.MeasureText(g, it.Label, Theme.Code).Width;
                Theme.Text(g, it.Detail, Theme.UiTiny, Theme.Dim, new Rectangle(lx + lw + Theme.S(10), r.Y, Math.Max(0, r.Right - lx - lw - Theme.S(14)), r.Height),
                    TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
            }
        }
    }
}

/// <summary>Dica de assinatura: a chamada e, no asm, o registrador de cada argumento na ABI do alvo.</summary>
public sealed class SignatureTip : Control
{
    private string _sig = "";
    private List<(string Param, string? Reg)> _args = [];
    private List<string> _notes = [];
    private int _current = -1;

    public SignatureTip()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint, true);
        Visible = false;
    }

    public string Signature => _sig;
    public int Current => _current;
    public IReadOnlyList<(string Param, string? Reg)> Args => _args;

    public void Set(JsonObject s, int current)
    {
        _sig = s["signature"]?.GetValue<string>() ?? "";
        var pars = s["params"]?.AsArray().Select(p => p?.GetValue<string>() ?? "").ToList() ?? [];
        var regs = s["registers"]?.AsArray().Select(p => p?.GetValue<string>()).ToList();
        _args = pars.Select((p, i) => (p, regs != null && i < regs.Count ? regs[i] : null)).ToList();
        _notes = s["notes"]?.AsArray().Select(p => p?.GetValue<string>() ?? "").ToList() ?? [];
        string abi = s["abi"]?.GetValue<string>() ?? "";
        if (regs != null && abi.Length > 0) _notes.Insert(0, "ABI " + (abi == "win64" ? "Win64" : "SysV") + (s["source"]?.GetValue<string>() is { Length: > 0 } src ? " · " + src : ""));
        SetCurrent(current);
    }

    /// <summary>Abre acima da linha do cursor, ou abaixo se nao cabe.</summary>
    public void ShowAt(CodeView view)
    {
        var p = view.CaretPoint;
        int y = p.Y - view.LineHeight - Height - 2;
        if (y < 0) y = p.Y + 2;
        Location = new Point(Math.Clamp(p.X - Theme.S(40), 0, Math.Max(0, view.ClientSize.Width - Width)), y);
        Visible = true;
        BringToFront();
    }

    public void SetCurrent(int current)
    {
        _current = current;
        int w = Theme.S(200), lines = 1 + (_args.Any(a => a.Reg != null) ? _args.Count : 0) + _notes.Count;
        using (var g = CreateGraphics())
        {
            w = Math.Max(w, TextRenderer.MeasureText(g, _sig, Theme.Code).Width + Theme.S(20));
            foreach (var n in _notes) w = Math.Max(w, TextRenderer.MeasureText(g, n, Theme.UiTiny).Width + Theme.S(20));
        }
        Size = new Size(Math.Min(w, Theme.S(900)), lines * Theme.S(20) + Theme.S(10));
        Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel2);
        using var border = new Pen(Theme.Lab);
        g.DrawRectangle(border, 0, 0, Width - 1, Height - 1);
        int y = Theme.S(5), x = Theme.S(10), h = Theme.S(20);
        Theme.Text(g, _sig, Theme.Code, Theme.Ink, new Rectangle(x, y, Width - 2 * x, h), TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
        if (_current >= 0 && _current < _args.Count)
        {
            // destaca o parametro atual dentro da assinatura
            int i = _sig.IndexOf(_args[_current].Param, StringComparison.Ordinal);
            if (i >= 0)
            {
                int x0 = TextRenderer.MeasureText(g, _sig[..i], Theme.Code, Size.Empty, TextFormatFlags.NoPadding).Width;
                int w0 = TextRenderer.MeasureText(g, _args[_current].Param, Theme.Code, Size.Empty, TextFormatFlags.NoPadding).Width;
                using var u = new Pen(Theme.Acc2, Theme.Sf(2));
                g.DrawLine(u, x + x0, y + h - 2, x + x0 + w0, y + h - 2);
            }
        }
        y += h;
        if (_args.Any(a => a.Reg != null))
            for (int k = 0; k < _args.Count; k++, y += h)
            {
                var (p, reg) = _args[k];
                Theme.Text(g, (reg ?? "?").PadRight(9), Theme.Code, k == _current ? Theme.Acc2 : Theme.Acc, new Rectangle(x, y, Theme.S(90), h));
                Theme.Text(g, p, Theme.Code, k == _current ? Theme.Ink : Theme.Mut, new Rectangle(x + Theme.S(90), y, Width - x - Theme.S(100), h));
            }
        foreach (var n in _notes) { Theme.Text(g, n, Theme.UiTiny, Theme.Dim, new Rectangle(x, y, Width - 2 * x, h)); y += h; }
    }
}

/// <summary>Autocompletar e dica de assinatura de um editor. Pede os candidatos ao servidor
/// (completions/signature) e filtra localmente enquanto o prefixo cresce.</summary>
public sealed class CompletionController
{
    public delegate Task<JsonNode?> CallFn(string cmd, object? args);

    private static readonly Regex AsmCall = new(@"^\s*(?:[\w.$@?]+:\s*)?call\s+([\w.$@?]+)\s*$", RegexOptions.IgnoreCase);
    private static readonly Regex AsmTarget = new(@"^\s*(?:[\w.$@?]+:\s*)?(call|jmp|j[a-z]{1,4}|loop\w*)\s+$", RegexOptions.IgnoreCase);
    private readonly CodeView _view;
    private readonly Func<CallFn?> _call;
    private readonly CompletionPopup _popup = new();
    private readonly SignatureTip _tip = new();
    private readonly System.Windows.Forms.Timer _timer = new();
    private List<CompletionItem> _all = [];
    private string _serverPrefix = "";
    private int _line = -1;
    private int _requestId;
    private string? _sigName;

    /// <summary>Atraso depois de digitar (0 = na hora; os testes usam 0).</summary>
    public int DelayMs { get; set; } = 120;
    public int MinPrefix { get; set; } = 2;

    public CompletionController(CodeView view, Func<CallFn?> call)
    {
        _view = view;
        _call = call;
        view.Controls.Add(_popup);
        view.Controls.Add(_tip);
        _popup.Accepted += Accept;
        view.KeyInterceptor = OnKey;
        view.CharTyped += OnChar;
        view.CaretMoved += OnCaretMoved;
        view.LostFocus += (_, _) => { if (!_popup.Focused) Close(); };
        _timer.Tick += async (_, _) => { _timer.Stop(); await Request(); };
    }

    public CompletionPopup Popup => _popup;
    public SignatureTip Tip => _tip;
    public bool IsOpen => _popup.Visible;

    private string Prefix()
    {
        string before = _view.CaretLineText[..Math.Min(_view.CaretColumn, _view.CaretLineText.Length)];
        var m = Regex.Match(before, @"[\w.$@?%#]*$");
        return m.Value;
    }

    private bool OnKey(Keys key)
    {
        if (key == (Keys.Control | Keys.Space)) { _ = Request(force: true); return true; }
        if (key == (Keys.Control | Keys.Shift | Keys.Space)) { _ = ShowSignatureForLine(); return true; }
        if (_popup.Visible)
        {
            switch (key)
            {
                case Keys.Down: _popup.MoveSelection(1); return true;
                case Keys.Up: _popup.MoveSelection(-1); return true;
                case Keys.PageDown: _popup.MoveSelection(CompletionPopup.MaxRows); return true;
                case Keys.PageUp: _popup.MoveSelection(-CompletionPopup.MaxRows); return true;
                case Keys.Enter:
                case Keys.Tab: Accept(); return true;
                case Keys.Escape: Close(); return true;
            }
        }
        if (_tip.Visible && key == Keys.Escape) { CloseTip(); return true; }
        return false;
    }

    private void OnChar(char c)
    {
        string before = _view.CaretLineText[..Math.Min(_view.CaretColumn, _view.CaretLineText.Length)];
        if (!_view.IsAsm)
        {
            if (c == '(') { var m = Regex.Match(before, @"([A-Za-z_]\w*)\s*\($"); if (m.Success) _ = ShowSignature(m.Groups[1].Value, 0); }
            else if (c == ',' && _tip.Visible) _tip.SetCurrent(CurrentArg(before));
            else if (c == ')' && _tip.Visible) CloseTip();
        }
        bool word = char.IsLetterOrDigit(c) || c is '_' or '.' or '$' or '@' or '?' or '%' or '#';
        if (word)
        {
            string p = Prefix();
            if (_popup.Visible && p.StartsWith(_serverPrefix, StringComparison.OrdinalIgnoreCase) && _serverPrefix.Length > 0) { Filter(p); return; }
            if (p.Length >= MinPrefix || c == '.') Schedule();
            else Close();
            return;
        }
        Close();
        if (_view.IsAsm && c == ' ' && AsmTarget.IsMatch(before)) Schedule();
    }

    private static int CurrentArg(string before)
    {
        int depth = 0, args = 0;
        for (int i = before.Length - 1; i >= 0; i--)
        {
            char ch = before[i];
            if (ch == ')') depth++;
            else if (ch == '(') { if (depth == 0) break; depth--; }
            else if (ch == ',' && depth == 0) args++;
        }
        return args;
    }

    private void OnCaretMoved()
    {
        if (_popup.Visible && (_view.CaretLine != _line || !Prefix().StartsWith(_serverPrefix, StringComparison.OrdinalIgnoreCase)))
            Close();
        if (_tip.Visible && _view.CaretLine != _line + 0 && _sigName != null && !_view.CaretLineText.Contains(_sigName)) CloseTip();
    }

    private void Schedule()
    {
        if (DelayMs <= 0) { _ = Request(); return; }
        _timer.Stop();
        _timer.Interval = DelayMs;
        _timer.Start();
    }

    public async Task Request(bool force = false)
    {
        var call = _call();
        if (call == null) return;
        int id = ++_requestId;
        string text = _view.CaretLineText;
        int col = _view.CaretColumn, line = _view.CaretLine;
        JsonObject? res;
        try { res = await call("completions", new { file = _view.FilePath, line, text, col }) as JsonObject; }
        catch (BackendException) { return; }
        if (id != _requestId || res == null || _view.CaretLine != line) return;
        _serverPrefix = res["prefix"]?.GetValue<string>() ?? "";
        _all = res["items"]?.AsArray().Select(n => n!.AsObject()).Select(o => new CompletionItem(
            o["label"]!.GetValue<string>(), o["insert"]?.GetValue<string>() ?? o["label"]!.GetValue<string>(),
            o["kind"]?.GetValue<string>() ?? "", o["detail"]?.GetValue<string>() ?? "")).ToList() ?? [];
        _line = line;
        Filter(Prefix(), force);
    }

    private void Filter(string prefix, bool force = false)
    {
        var items = _all.Where(i => prefix.Length == 0 || i.Label.StartsWith(prefix, StringComparison.OrdinalIgnoreCase)
                                    || (prefix.Length >= 3 && i.Label.Contains(prefix, StringComparison.OrdinalIgnoreCase))).ToList();
        // so o proprio prefixo digitado: nada a completar
        if (items.Count == 0 || (!force && items.Count == 1 && items[0].Label == prefix)) { Close(); return; }
        _popup.SetItems(items);
        _popup.ShowAt(_view);
    }

    public void Accept()
    {
        var it = _popup.Selected;
        if (it == null) { Close(); return; }
        string prefix = Prefix();
        Close();
        _view.ReplaceBeforeCaret(prefix.Length, it.Insert);
        if (_view.IsAsm && AsmCall.Match(_view.CaretLineText) is { Success: true } m && _view.CaretColumn >= _view.CaretLineText.TrimEnd().Length)
            _ = ShowSignature(m.Groups[1].Value, -1);
    }

    public void Close()
    {
        _timer.Stop();
        _popup.Visible = false;
    }

    private void CloseTip()
    {
        _tip.Visible = false;
        _sigName = null;
    }

    /// <summary>Ctrl+Shift+Espaco: assinatura do call da linha (asm) ou da chamada aberta (C).</summary>
    public async Task ShowSignatureForLine()
    {
        string before = _view.CaretLineText[..Math.Min(_view.CaretColumn, _view.CaretLineText.Length)];
        if (_view.IsAsm)
        {
            var m = AsmCall.Match(_view.CaretLineText.TrimEnd());
            if (m.Success) await ShowSignature(m.Groups[1].Value, -1);
            return;
        }
        int depth = 0;
        for (int i = before.Length - 1; i >= 0; i--)
        {
            if (before[i] == ')') depth++;
            else if (before[i] == '(')
            {
                if (depth > 0) { depth--; continue; }
                var m = Regex.Match(before[..i], @"([A-Za-z_]\w*)\s*$");
                if (m.Success) await ShowSignature(m.Groups[1].Value, CurrentArg(before));
                return;
            }
        }
    }

    public async Task ShowSignature(string name, int current)
    {
        var call = _call();
        if (call == null) return;
        JsonObject? s;
        try { s = await call("signature", new { file = _view.FilePath, name }) as JsonObject; }
        catch (BackendException) { return; }
        if (s == null || s["signature"] == null) { CloseTip(); return; }
        _sigName = name;
        _line = _view.CaretLine;
        _tip.Set(s, current);
        _tip.ShowAt(_view);
    }
}
