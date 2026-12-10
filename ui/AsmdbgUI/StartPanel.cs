namespace AsmdbgUI;

/// <summary>Tela inicial (E6): projetos recentes (Enter/duplo clique abre; os que sumiram do disco aparecem
/// apagados) e os atalhos de novo/abrir projeto.</summary>
public sealed class StartPanel : Panel
{
    private readonly NeonGrid _grid = new();
    private readonly NeonButton _new = new("✚", "Novo projeto"), _open = new("⌂", "Abrir pasta…");

    public event Func<string, Task>? OpenRequested;
    public event Func<Task>? NewRequested;
    public event Func<Task>? BrowseRequested;

    public StartPanel()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Panel;
        _grid.AddColumn("Projeto", 220);
        _grid.AddColumn("Pasta", 500, flex: true);
        _grid.ItemActivate += async (_, _) => { if (_grid.SelectedRow?.Tag is string p && OpenRequested != null) await OpenRequested(p); };
        _new.Click += async (_, _) => { if (NewRequested != null) await NewRequested(); };
        _open.Click += async (_, _) => { if (BrowseRequested != null) await BrowseRequested(); };
        Controls.AddRange([_new, _open, _grid]);
        Reload();
    }

    public NeonGrid Grid => _grid;

    public void Reload()
    {
        var rows = new List<GridRow>();
        foreach (var p in Theme.RecentProjects)
        {
            bool exists = Directory.Exists(p) || File.Exists(p);
            string name = File.Exists(p) ? Path.GetFileName(Path.GetDirectoryName(p) ?? p) + " (" + Path.GetFileName(p) + ")" : Path.GetFileName(p.TrimEnd('\\', '/'));
            rows.Add(new GridRow(name, p) { Tag = p, CellFore = [exists ? Theme.Ink : Theme.Dim, exists ? Theme.Mut : Theme.Dim] });
        }
        _grid.SetRows(rows);
        if (rows.Count > 0) _grid.SelectedIndex = 0;
        Invalidate();
    }

    private int Head => Theme.S(96);

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_grid == null) return;
        int x = Theme.S(18);
        _new.Location = new Point(x, Theme.S(52));
        _open.Location = new Point(_new.Right + Theme.S(8), Theme.S(52));
        _grid.Bounds = new Rectangle(0, Head, Width, Math.Max(0, Height - Head));
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        Theme.Text(g, "Projetos recentes", Theme.Title, Theme.Ink, Theme.S(18), Theme.S(14));
        if (Theme.RecentProjects.Count == 0)
            Theme.Text(g, "nenhum ainda: crie um projeto ou abra uma pasta", Theme.UiSmall, Theme.Mut, Theme.S(18), Head + Theme.S(36));
    }
}
