using System.ComponentModel;
using System.Drawing.Drawing2D;

namespace AsmdbgUI;

public sealed class GridColumn
{
    public GridColumn(string header, int width, bool flex) { Header = header; Width = width; Flex = flex; }
    public string Header { get; internal set; }
    /// <summary>Comparacao para ordenar pela coluna (clique no cabecalho); null = nao ordena.</summary>
    public Comparison<GridRow>? Sort { get; set; }
    public int Width { get; internal set; }
    public bool Flex { get; }
}

public sealed class GridRow
{
    public GridRow(params string[] cells) { Cells = cells; }
    public string[] Cells { get; }
    public object? Tag { get; set; }
    /// <summary>Cor do texto da linha (padrao --ink).</summary>
    public Color? Fore { get; set; }
    /// <summary>Cor por celula (sobrepoe Fore).</summary>
    public Color?[]? CellFore { get; set; }
    /// <summary>Linha atual (tr.curd): fundo --cur e primeira celula em --acc.</summary>
    public bool Current { get; set; }
    /// <summary>Severidade ("error"/"warning") quando a coluna 0 e um selo .sev.</summary>
    public string? Severity { get; set; }
}

/// <summary>Pinta uma celula; devolve true quando tratou o desenho.</summary>
public delegate bool CellPainter(Graphics g, Rectangle r, GridRow row, int col, Color fore);

/// <summary>Tabela do mockup (table/th/td): cabecalho fixo em caixa-alta, linhas com hover e selecao.</summary>
public sealed class NeonGrid : NeonControl
{
    private readonly List<GridColumn> _cols = [];
    private List<GridRow> _rows = [];
    private int _sel = -1, _hover = -1;
    private readonly NeonScrollBar _v = new(true) { Dock = DockStyle.Right, Visible = false };
    private readonly ToolTip _tip = Theme.MakeToolTip();
    private string? _tipText;
    private int _sortCol = -1;
    private bool _sortDesc;

    public NeonGrid()
    {
        SetStyle(ControlStyles.Selectable, true);
        Controls.Add(_v);
        _v.Scroll += (_, _) => Invalidate();
        Font = Theme.Data;
    }

    public static int RowH => Theme.S(24);
    public static int HeaderH => Theme.S(28);
    public event EventHandler? SelectedIndexChanged;
    public event EventHandler? ItemActivate;
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public CellPainter? Painter { get; set; }
    public IReadOnlyList<GridRow> Rows => _rows;
    public GridRow? SelectedRow => _sel >= 0 && _sel < _rows.Count ? _rows[_sel] : null;

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int SelectedIndex
    {
        get => _sel;
        set
        {
            int v = Math.Clamp(value, -1, _rows.Count - 1);
            if (v == _sel) return;
            _sel = v;
            EnsureVisible(v);
            Invalidate();
            SelectedIndexChanged?.Invoke(this, EventArgs.Empty);
        }
    }

    public void AddColumn(string header, int width, bool flex = false, Comparison<GridRow>? sort = null) =>
        _cols.Add(new GridColumn(header, width, flex) { Sort = sort });

    /// <summary>Troca o titulo e a largura de uma coluna.</summary>
    public void SetColumn(int col, string header, int width)
    {
        (_cols[col].Header, _cols[col].Width) = (header, width);
        Invalidate();
    }

    /// <summary>Ordenacao atual (coluna, decrescente); muda pelo clique no cabecalho.</summary>
    public event Action? SortChanged;
    public (int Column, bool Descending) SortOrder => (_sortCol, _sortDesc);

    public void SortBy(int col, bool descending)
    {
        if (col < 0 || col >= _cols.Count || _cols[col].Sort == null) return;
        _sortCol = col;
        _sortDesc = descending;
        var keep = SelectedRow;
        ApplySort();
        _sel = keep == null ? -1 : _rows.IndexOf(keep);
        EnsureVisible(_sel);
        Invalidate();
        SortChanged?.Invoke();
    }

    private void ApplySort()
    {
        if (_sortCol < 0 || _cols[_sortCol].Sort is not { } cmp) return;
        // estavel: empata pela ordem original
        var idx = _rows.Select((r, i) => (r, i)).ToList();
        idx.Sort((a, b) =>
        {
            int c = cmp(a.r, b.r);
            if (_sortDesc) c = -c;
            return c != 0 ? c : a.i.CompareTo(b.i);
        });
        _rows = idx.Select(t => t.r).ToList();
    }

    public void SetRows(IEnumerable<GridRow> rows)
    {
        _rows = rows.ToList();
        ApplySort();
        _sel = -1;
        _hover = -1;
        UpdateScroll();
        _v.Value = 0;
        Invalidate();
    }

    /// <summary>Linhas novas da mesma lista: a rolagem fica onde estava, e a selecao vai para a linha pedida (-1 = nenhuma)
    /// sem rolar ate ela.</summary>
    public void UpdateRows(IEnumerable<GridRow> rows, Func<IReadOnlyList<GridRow>, int> select)
    {
        int scroll = _v.Value;
        SetRows(rows);
        _v.Value = Math.Clamp(scroll, 0, Math.Max(0, _rows.Count - VisibleRows));
        _sel = Math.Clamp(select(_rows), -1, _rows.Count - 1);
        SelectedIndexChanged?.Invoke(this, EventArgs.Empty);
    }

    public void AddRow(GridRow row)
    {
        _rows.Add(row);
        UpdateScroll();
        Invalidate();
    }

    public void Clear() => SetRows([]);

    private int VisibleRows => Math.Max(1, (Height - HeaderH) / RowH);

    private void UpdateScroll()
    {
        _v.Minimum = 0;
        _v.LargeChange = VisibleRows;
        _v.Maximum = Math.Max(0, _rows.Count - 1);
        _v.Visible = _rows.Count > VisibleRows;
    }

    protected override void OnResize(EventArgs e) { base.OnResize(e); UpdateScroll(); }

    public void EnsureVisible(int i)
    {
        if (i < 0) return;
        if (i < _v.Value) _v.Value = i;
        else if (i >= _v.Value + VisibleRows) _v.Value = i - VisibleRows + 1;
    }

    private int[] ColumnWidths()
    {
        int avail = Width - (_v.Visible ? _v.Width : 0);
        var w = _cols.Select(c => Theme.S(c.Width)).ToArray();
        int flex = _cols.FindIndex(c => c.Flex);
        if (flex < 0) flex = _cols.Count - 1;
        if (flex >= 0)
        {
            int others = w.Where((_, i) => i != flex).Sum();
            w[flex] = Math.Max(Theme.S(60), avail - others);
        }
        return w;
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        var widths = ColumnWidths();
        int right = Width - (_v.Visible ? _v.Width : 0);
        int pad = Theme.S(10);
        int first = _v.Value;
        using var rowLine = new Pen(Theme.RowLine);
        for (int k = 0; first + k < _rows.Count; k++)
        {
            int i = first + k;
            int y = HeaderH + k * RowH;
            if (y > Height) break;
            var row = _rows[i];
            var rr = new Rectangle(0, y, right, RowH);
            if (i == _sel || row.Current) { using var b = new SolidBrush(Theme.Cur); g.FillRectangle(b, rr); }
            else if (i == _hover) { using var b = new SolidBrush(Theme.Sel); g.FillRectangle(b, rr); }
            g.DrawLine(rowLine, 0, y + RowH - 1, right, y + RowH - 1);
            int x = 0;
            for (int c = 0; c < _cols.Count && c < row.Cells.Length; c++)
            {
                var cr = new Rectangle(x + pad, y, Math.Max(0, widths[c] - 2 * pad), RowH - 1);
                Color fore = row.CellFore != null && c < row.CellFore.Length && row.CellFore[c] is Color cc ? cc
                    : row.Current && c == 0 ? Theme.Acc : row.Fore ?? Theme.Ink;
                if (c == 0 && row.Severity != null) DrawSeverity(g, cr, row.Severity);
                else if (Painter == null || !Painter(g, cr, row, c, fore)) Theme.Text(g, row.Cells[c], Font, fore, cr);
                x += widths[c];
            }
        }
        // cabecalho fixo (th)
        var hr = new Rectangle(0, 0, right, HeaderH);
        using (var hb = new SolidBrush(Theme.Panel)) g.FillRectangle(hb, hr);
        using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, 0, HeaderH - 1, right, HeaderH - 1);
        int hx = 0;
        int hy = (HeaderH - Theme.Measure("A", Theme.UiTiny).Height) / 2;
        for (int c = 0; c < _cols.Count; c++)
        {
            bool sorted = c == _sortCol;
            int end = Theme.Spaced(g, _cols[c].Header.ToUpperInvariant(), Theme.UiTiny, sorted ? Theme.Acc2 : Theme.Mut, hx + pad, hy, 0.07, hx + widths[c] - Theme.S(14));
            if (sorted) Theme.Text(g, _sortDesc ? "▼" : "▲", Theme.UiTiny, Theme.Acc2, end + Theme.S(5), hy);
            hx += widths[c];
        }
    }

    /// <summary>Nome em portugues da severidade (as desconhecidas aparecem como vieram).</summary>
    public static string SeverityLabel(string severity) => severity switch
    {
        "error" => "erro",
        "warning" => "aviso",
        "info" or "note" => "info",
        "hint" => "dica",
        _ => severity,
    };

    /// <summary>Ordem para ordenar: erro, aviso, demais.</summary>
    public static int SeverityRank(string? severity) => severity switch { "error" => 0, "warning" => 1, "info" or "note" => 2, "hint" => 3, _ => 4 };

    private int ColumnAt(int x)
    {
        var widths = ColumnWidths();
        int cx = 0;
        for (int c = 0; c < widths.Length; c++)
        {
            if (x >= cx && x < cx + widths[c]) return c;
            cx += widths[c];
        }
        return -1;
    }

    internal static void DrawSeverity(Graphics g, Rectangle cr, string severity)
    {
        string text = SeverityLabel(severity);
        var r = new Rectangle(cr.X, cr.Y + (cr.Height - Theme.S(16)) / 2, Math.Max(Theme.S(44), Theme.Measure(text, Theme.Badge).Width + Theme.S(8)), Theme.S(16));
        var old = g.SmoothingMode;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        Theme.FillRound(g, Theme.SevColor(severity), r, Theme.S(3));
        g.SmoothingMode = old;
        Theme.Text(g, text, Theme.Badge, Theme.Bg, r, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
    }

    private int RowAt(int y)
    {
        if (y < HeaderH) return -1;
        int i = (y - HeaderH) / RowH + _v.Value;
        return i < _rows.Count ? i : -1;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        int h = RowAt(e.Y);
        if (h != _hover) { _hover = h; Invalidate(); }
        int hc = e.Y < HeaderH ? ColumnAt(e.X) : -1;
        Cursor = hc >= 0 && _cols[hc].Sort != null ? Cursors.Hand : Cursors.Default;
        if (hc >= 0 && _cols[hc].Sort != null)
        {
            string ht = "Ordenar por " + _cols[hc].Header.ToLowerInvariant() + " (clique de novo inverte)";
            if (ht != _tipText) { _tipText = ht; _tip.SetToolTip(this, ht); }
            return;
        }
        // dica com o texto inteiro da celula quando ele nao cabe
        string? tip = null;
        if (h >= 0)
        {
            var widths = ColumnWidths();
            int x = 0;
            for (int c = 0; c < _cols.Count; c++)
            {
                if (e.X >= x && e.X < x + widths[c] && c < _rows[h].Cells.Length)
                {
                    string t = _rows[h].Cells[c];
                    if (Theme.Measure(t, Font).Width > widths[c] - Theme.S(20)) tip = t;
                    break;
                }
                x += widths[c];
            }
        }
        if (tip != _tipText) { _tipText = tip; _tip.SetToolTip(this, tip); }
    }

    protected override void OnMouseLeave(EventArgs e) { _hover = -1; Invalidate(); base.OnMouseLeave(e); }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        Focus();
        if (e.Y < HeaderH && e.Button == MouseButtons.Left)
        {
            // clique no cabecalho: ordena; de novo na mesma coluna inverte
            int c = ColumnAt(e.X);
            if (c >= 0 && _cols[c].Sort != null) SortBy(c, c == _sortCol && !_sortDesc);
            return;
        }
        int i = RowAt(e.Y);
        if (i >= 0) SelectedIndex = i;
        base.OnMouseDown(e);
    }

    protected override void OnMouseDoubleClick(MouseEventArgs e)
    {
        if (RowAt(e.Y) >= 0) ItemActivate?.Invoke(this, EventArgs.Empty);
    }

    protected override void OnMouseWheel(MouseEventArgs e)
    {
        _v.Value -= Math.Sign(e.Delta) * 3;
        Invalidate();
    }

    protected override bool IsInputKey(Keys keyData) =>
        (keyData & Keys.KeyCode) is Keys.Up or Keys.Down or Keys.PageUp or Keys.PageDown or Keys.Home or Keys.End || base.IsInputKey(keyData);

    protected override void OnKeyDown(KeyEventArgs e)
    {
        switch (e.KeyCode)
        {
            case Keys.Up: SelectedIndex = Math.Max(0, _sel - 1); break;
            case Keys.Down: SelectedIndex = Math.Min(_rows.Count - 1, _sel + 1); break;
            case Keys.PageUp: SelectedIndex = Math.Max(0, _sel - VisibleRows); break;
            case Keys.PageDown: SelectedIndex = Math.Min(_rows.Count - 1, _sel + VisibleRows); break;
            case Keys.Home: SelectedIndex = 0; break;
            case Keys.End: SelectedIndex = _rows.Count - 1; break;
            case Keys.Enter: if (_sel >= 0) ItemActivate?.Invoke(this, EventArgs.Empty); break;
            default: base.OnKeyDown(e); return;
        }
        e.Handled = true;
    }
}

/// <summary>Arvore de arquivos (.tree): pastas em caixa-alta, arquivos com selo de achados.</summary>
public sealed class FileTree : NeonControl
{
    private sealed record Row(bool IsDir, string Text, string Key);
    private readonly List<(string Label, List<string> Files)> _groups = [];
    private readonly HashSet<string> _collapsed = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<string, (int Errors, int Warnings)> _badges = new(StringComparer.OrdinalIgnoreCase);
    private List<Row> _rows = [];
    private int _hover = -1;
    private string? _active;
    private readonly NeonScrollBar _v = new(true) { Dock = DockStyle.Right, Visible = false };

    public FileTree()
    {
        Controls.Add(_v);
        _v.Scroll += (_, _) => Invalidate();
        Font = Theme.Tree;
    }

    public event Action<string>? FileActivated;
    private static int RowH => Theme.S(22);
    private static int DirH => Theme.S(28);

    public void SetFiles(IEnumerable<(string Dir, string Path)> files)
    {
        _groups.Clear();
        foreach (var (dir, path) in files)
        {
            int i = _groups.FindIndex(gr => string.Equals(gr.Label, dir, StringComparison.OrdinalIgnoreCase));
            if (i < 0) { _groups.Add((dir, [])); i = _groups.Count - 1; }
            _groups[i].Files.Add(path);
        }
        Rebuild();
    }

    public void SetBadges(IEnumerable<(string Path, string Severity)> findings)
    {
        _badges.Clear();
        foreach (var (p, sev) in findings)
        {
            _badges.TryGetValue(p, out var c);
            _badges[p] = sev == "error" ? (c.Errors + 1, c.Warnings) : (c.Errors, c.Warnings + 1);
        }
        Invalidate();
    }

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string? ActivePath { get => _active; set { if (!string.Equals(_active, value, StringComparison.OrdinalIgnoreCase)) { _active = value; Invalidate(); } } }

    private void Rebuild()
    {
        _rows = [];
        foreach (var (label, files) in _groups)
        {
            _rows.Add(new Row(true, label, label));
            if (_collapsed.Contains(label)) continue;
            foreach (var f in files) _rows.Add(new Row(false, Path.GetFileName(f), f));
        }
        UpdateScroll();
        Invalidate();
    }

    private int ContentHeight => _rows.Sum(r => r.IsDir ? DirH : RowH) + Theme.S(12);

    private void UpdateScroll()
    {
        _v.Minimum = 0;
        _v.LargeChange = Math.Max(1, Height);
        _v.Maximum = Math.Max(0, ContentHeight);
        _v.Visible = ContentHeight > Height;
    }

    protected override void OnResize(EventArgs e) { base.OnResize(e); UpdateScroll(); }

    private IEnumerable<(int Index, Rectangle Bounds)> RowBounds()
    {
        int y = Theme.S(6) - _v.Value;
        int w = Width - (_v.Visible ? _v.Width : 0);
        for (int i = 0; i < _rows.Count; i++)
        {
            int h = _rows[i].IsDir ? DirH : RowH;
            yield return (i, new Rectangle(0, y, w, h));
            y += h;
        }
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        foreach (var (i, r) in RowBounds())
        {
            if (r.Bottom < 0) continue;
            if (r.Y > Height) break;
            var row = _rows[i];
            if (row.IsDir)
            {
                string text = (_collapsed.Contains(row.Key) ? "▸ " : "▾ ") + row.Text.ToUpperInvariant() + "/";
                int ty = r.Bottom - Theme.S(4) - Theme.Measure("A", Theme.UiTiny).Height;
                Theme.Spaced(g, text, Theme.UiTiny, Theme.Mut, Theme.S(12), ty, 0.06, r.Right - Theme.S(8));
                continue;
            }
            bool active = string.Equals(row.Key, _active, StringComparison.OrdinalIgnoreCase);
            if (active) { using var b = new SolidBrush(Theme.Cur); g.FillRectangle(b, r); }
            else if (i == _hover) { using var b = new SolidBrush(Theme.Sel); g.FillRectangle(b, r); }
            int badgeW = 0;
            if (_badges.TryGetValue(row.Key, out var c) && c.Errors + c.Warnings > 0)
            {
                string n = (c.Errors > 0 ? c.Errors : c.Warnings).ToString();
                badgeW = Math.Max(Theme.S(16), Theme.Measure(n, Theme.Badge).Width + Theme.S(10));
                var br = new Rectangle(r.Right - Theme.S(12) - badgeW, r.Y + (r.Height - Theme.S(14)) / 2, badgeW, Theme.S(14));
                Theme.FillRound(g, c.Errors > 0 ? Theme.Err : Theme.Warn, br, Theme.S(7));
                Theme.Text(g, n, Theme.Badge, Theme.Bg, br, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            }
            var tr = new Rectangle(Theme.S(22), r.Y, r.Width - Theme.S(22) - Theme.S(12) - badgeW - Theme.S(6), r.Height);
            Theme.Text(g, row.Text, Font, Theme.Ink, tr);
        }
    }

    private int HitRow(Point p)
    {
        foreach (var (i, r) in RowBounds()) if (r.Contains(p)) return i;
        return -1;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        int h = HitRow(e.Location);
        if (h != _hover) { _hover = h; Invalidate(); }
        Cursor = h >= 0 ? Cursors.Hand : Cursors.Default;
    }

    protected override void OnMouseLeave(EventArgs e) { _hover = -1; Invalidate(); base.OnMouseLeave(e); }

    /// <summary>Clique direito num arquivo (nao abre o arquivo).</summary>
    public event Action<string, Point>? FileContextRequested;

    protected override void OnMouseDown(MouseEventArgs e)
    {
        int h = HitRow(e.Location);
        if (h < 0) return;
        var row = _rows[h];
        if (e.Button == MouseButtons.Right)
        {
            if (!row.IsDir) FileContextRequested?.Invoke(row.Key, e.Location);
            return;
        }
        if (e.Button != MouseButtons.Left) return;
        if (row.IsDir)
        {
            if (!_collapsed.Remove(row.Key)) _collapsed.Add(row.Key);
            Rebuild();
        }
        else FileActivated?.Invoke(row.Key);
    }

    protected override void OnMouseWheel(MouseEventArgs e)
    {
        _v.Value -= Math.Sign(e.Delta) * RowH * 3;
        Invalidate();
    }
}
