namespace AsmdbgUI;

/// <summary>Barra de busca/substituicao do editor (Ctrl+F / Ctrl+H), no topo do painel de codigo.</summary>
internal sealed class FindBar : Panel
{
    private readonly Func<CodeView?> _view;
    private readonly TextBox _find = new(), _replace = new();
    private readonly Field _findField, _replaceField;
    private readonly NeonButton _case = new("", "Aa"), _prev = new("↑", ""), _next = new("↓", ""), _toggle = new("⇄", ""), _close = new("✕", "");
    private readonly NeonButton _replaceOne = new("", "Substituir"), _replaceAll = new("", "Todos");
    private readonly ToolTip _tip = Theme.MakeToolTip();
    private CodeView? _target;
    private bool _showReplace;
    private string _count = "";

    public FindBar(Func<CodeView?> view)
    {
        _view = view;
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Panel2;
        Visible = false;
        _findField = new Field(_find, Theme.S(200));
        _replaceField = new Field(_replace, Theme.S(200));
        foreach (var f in new[] { _findField, _replaceField }) f.BackColor = Theme.Panel2;
        Controls.AddRange([_findField, _case, _prev, _next, _toggle, _close, _replaceField, _replaceOne, _replaceAll]);
        foreach (var b in new[] { _prev, _next, _toggle, _close }) b.Width = Theme.S(30);
        _tip.SetToolTip(_case, "Diferenciar maiúsculas e minúsculas");
        _tip.SetToolTip(_prev, "Anterior (Shift+Enter / Shift+F3)");
        _tip.SetToolTip(_next, "Próxima (Enter / F3)");
        _tip.SetToolTip(_toggle, "Mostrar/ocultar substituir (Ctrl+H)");
        _tip.SetToolTip(_close, "Fechar (Esc)");
        _tip.SetToolTip(_replaceOne, "Substituir a ocorrência selecionada e ir para a próxima");
        _tip.SetToolTip(_replaceAll, "Substituir todas no arquivo (Ctrl+Z desfaz)");
        _find.TextChanged += (_, _) => { Apply(); _target?.FindNext(Query, MatchCase, includeCurrent: true); UpdateCount(); };
        _find.KeyDown += OnFieldKey;
        _replace.KeyDown += (s, e) =>
        {
            if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; DoReplace(e.Control); }
            else OnFieldKey(s, e);
        };
        _case.Click += (_, _) => { _case.Active = !_case.Active; Apply(); UpdateCount(); };
        _prev.Click += (_, _) => Next(backward: true);
        _next.Click += (_, _) => Next(backward: false);
        _toggle.Click += (_, _) => { _showReplace = !_showReplace; UpdateHeight(); };
        _close.Click += (_, _) => CloseBar();
        _replaceOne.Click += (_, _) => DoReplace(all: false);
        _replaceAll.Click += (_, _) => DoReplace(all: true);
        UpdateHeight();
    }

    public string Query => _find.Text;
    public bool MatchCase => _case.Active;
    private static int RowH => Theme.S(36);

    private void OnFieldKey(object? sender, KeyEventArgs e)
    {
        if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; Next(e.Shift); }
        else if (e.KeyCode == Keys.Escape) { e.SuppressKeyPress = true; CloseBar(); }
    }

    private void UpdateHeight()
    {
        _replaceField.Visible = _replaceOne.Visible = _replaceAll.Visible = _showReplace;
        _toggle.Active = _showReplace;
        Height = RowH * (_showReplace ? 2 : 1) + 1;
        PerformLayout();
        Invalidate();
    }

    public void Open(bool replace)
    {
        _showReplace = replace || _showReplace && Visible;
        UpdateHeight();
        Visible = true;
        Retarget();
        string sel = _target?.SelectedText ?? "";
        if (sel.Length > 0 && !sel.Contains('\n')) _find.Text = sel;
        Apply();
        UpdateCount();
        var box = replace && _find.Text.Length > 0 ? _replace : _find;
        box.Focus();
        box.SelectAll();
    }

    public void CloseBar()
    {
        Visible = false;
        _target?.SetSearch(null, false);
        _target?.Focus();
    }

    /// <summary>O editor ativo mudou: a busca passa a valer nele.</summary>
    public void Retarget()
    {
        var v = _view();
        if (v == _target) return;
        if (_target != null)
        {
            _target.SetSearch(null, false);
            _target.CaretMoved -= UpdateCount;
        }
        _target = v;
        if (_target != null) _target.CaretMoved += UpdateCount;
        if (Visible) { Apply(); UpdateCount(); }
    }

    public void Next(bool backward)
    {
        Retarget();
        if (_target == null || Query.Length == 0) return;
        _target.FindNext(Query, MatchCase, backward);
        UpdateCount();
    }

    private void DoReplace(bool all)
    {
        Retarget();
        if (_target == null || Query.Length == 0) return;
        if (all)
        {
            int n = _target.ReplaceAll(Query, _replace.Text, MatchCase);
            _count = n == 1 ? "1 trocada" : $"{n} trocadas";
            Invalidate();
            return;
        }
        _target.ReplaceCurrent(Query, _replace.Text, MatchCase);
        UpdateCount();
    }

    private void Apply()
    {
        Retarget();
        _target?.SetSearch(Visible ? Query : null, MatchCase);
    }

    private void UpdateCount()
    {
        if (!Visible || _target == null) return;
        if (Query.Length == 0) _count = "";
        else
        {
            var (i, n) = _target.MatchInfo(Query, MatchCase);
            _count = n == 0 ? "nenhum" : i > 0 ? $"{i} de {n}" : $"{n} no arquivo";
        }
        _findField.Invalidate();
        Invalidate();
    }

    private int LabelW => Theme.S(78);
    private int CountW => Theme.S(96);

    protected override void OnLayout(LayoutEventArgs levent)
    {
        if (_close == null) return; // chamado pelo construtor base
        int pad = Theme.S(8), gap = Theme.S(4), h = Theme.S(28);
        int y1 = (RowH - h) / 2;
        int x = Width - pad;
        foreach (var b in new[] { _close, _toggle, _next, _prev, _case })
        {
            x -= b.Width;
            b.SetBounds(x, y1, b.Width, h);
            x -= gap;
        }
        x -= CountW;
        int left = pad + LabelW;
        _findField.SetBounds(left, y1, Math.Max(Theme.S(80), x - left - gap), h);
        int y2 = RowH + y1;
        int rx = Width - pad;
        foreach (var b in new[] { _replaceAll, _replaceOne })
        {
            rx -= b.Width;
            b.SetBounds(rx, y2, b.Width, h);
            rx -= gap;
        }
        _replaceField.SetBounds(left, y2, _findField.Width, h);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel2);
        using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, 0, Height - 1, Width, Height - 1);
        int ty = (RowH - Theme.Measure("A", Theme.TitleSmall).Height) / 2;
        Theme.Spaced(g, "BUSCAR", Theme.TitleSmall, Theme.Acc2, Theme.S(10), ty, 0.14);
        if (_showReplace) Theme.Spaced(g, "TROCAR", Theme.TitleSmall, Theme.Acc2, Theme.S(10), RowH + ty, 0.14);
        var cr = new Rectangle(_findField.Right + Theme.S(8), 0, CountW - Theme.S(4), RowH);
        Theme.Text(g, _count, Theme.UiSmall, _count == "nenhum" ? Theme.Err : Theme.Mut, cr);
    }
}
