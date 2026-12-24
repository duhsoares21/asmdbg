namespace AsmdbgUI;

/// <summary>"Configurações" (menu ☰): tema e efeitos. Cada clique ja grava; o tema so entra na proxima abertura.</summary>
public sealed class SettingsDialog : Form
{
    private readonly List<ThemeCard> _cards = [];
    private readonly Label _themeNote = new() { AutoSize = false }, _effectsNote = new() { AutoSize = false };
    private readonly NeonButton _decoration = new("", ""), _motion = new("", ""), _close = new("", "Fechar");

    public SettingsDialog()
    {
        Text = "Configurações";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        KeyPreview = true;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(660), Theme.S(420));
        foreach (var palette in Palette.All)
        {
            var card = new ThemeCard(palette);
            card.Click += (_, _) => Choose(palette);
            _cards.Add(card);
            Controls.Add(card);
        }
        foreach (var note in new[] { _themeNote, _effectsNote })
        {
            note.Font = Theme.UiSmall;
            note.ForeColor = Theme.Mut;
        }
        _effectsNote.Text = "Decoração: sol, grade, estrelas, horizonte e tela de abertura (só no Synthwave). Movimento: as animações, em todos os temas.";
        // no Light e no Dark nao ha decoracao para ligar
        _decoration.Enabled = Theme.Neon;
        _decoration.Click += (_, _) => { Theme.Decoration = !Theme.Decoration; ShowState(); };
        _motion.Click += (_, _) => { Theme.Motion = !Theme.Motion; ShowState(); };
        _close.Click += (_, _) => Close();
        Controls.AddRange([_themeNote, _decoration, _motion, _effectsNote, _close]);
        HandleCreated += (_, _) => Theme.TitleBar(this);
        KeyDown += (_, e) => { if (e.KeyCode == Keys.Escape) Close(); };
        ShowState();
    }

    internal IReadOnlyList<ThemeCard> Cards => _cards;
    internal NeonButton DecorationButton => _decoration;
    public string ThemeNote => _themeNote.Text;

    private void Choose(Palette palette)
    {
        Theme.Chosen = palette;
        ShowState();
    }

    private void ShowState()
    {
        var chosen = Theme.Chosen;
        foreach (var card in _cards) card.Chosen = card.Palette == chosen;
        bool pending = chosen != Theme.Current;
        _themeNote.Text = pending
            ? $"O tema {chosen.Title} entra quando você fechar e abrir o asmdbg de novo. Até lá continua o {Theme.Current.Title}."
            : "O tema vale também para o TimeFlow. A troca entra na próxima abertura do programa.";
        _themeNote.ForeColor = pending ? Theme.Warn : Theme.Mut;
        _decoration.SetLabel("", (Theme.Decoration ? "■ " : "□ ") + "Decoração");
        _decoration.Active = Theme.Decoration;
        _motion.SetLabel("", (Theme.Motion ? "■ " : "□ ") + "Movimento");
        _motion.Active = Theme.Motion;
        PerformLayout();
    }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_cards == null || _cards.Count == 0) return;   // chamado pelo construtor base
        int x0 = Theme.S(20), w = ClientSize.Width - 2 * x0, gap = Theme.S(12), y = Theme.S(42);
        int cw = (w - gap * (_cards.Count - 1)) / _cards.Count;
        for (int i = 0; i < _cards.Count; i++) _cards[i].Bounds = new Rectangle(x0 + i * (cw + gap), y, cw, Theme.S(150));
        y += Theme.S(158);
        _themeNote.Bounds = new Rectangle(x0, y, w, Theme.S(36));
        y += Theme.S(74);
        _decoration.Location = new Point(x0, y);
        _motion.Location = new Point(_decoration.Right + Theme.S(8), y);
        y += _motion.Height + Theme.S(8);
        _effectsNote.Bounds = new Rectangle(x0, y, w, Theme.S(36));
        _close.Location = new Point(ClientSize.Width - x0 - _close.Width, ClientSize.Height - Theme.S(16) - _close.Height);
        Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        base.OnPaint(e);
        Theme.Spaced(e.Graphics, "TEMA", Theme.TitleSmall, Theme.Acc2, Theme.S(20), Theme.S(18), 0.14);
        Theme.Spaced(e.Graphics, "EFEITOS", Theme.TitleSmall, Theme.Acc2, Theme.S(20), _motion.Top - Theme.S(24), 0.14);
    }
}

/// <summary>Um tema na tela de Configuracoes: amostra de codigo pintada com as cores dele, nome e descricao.</summary>
internal sealed class ThemeCard : NeonControl
{
    private bool _chosen, _hover;

    public ThemeCard(Palette palette)
    {
        Palette = palette;
        SetStyle(ControlStyles.Selectable, true);
        TabStop = true;
        Cursor = Cursors.Hand;
        AccessibleRole = AccessibleRole.RadioButton;
        AccessibleName = palette.Title;
    }

    public Palette Palette { get; }

    [System.ComponentModel.DesignerSerializationVisibility(System.ComponentModel.DesignerSerializationVisibility.Hidden)]
    public bool Chosen { get => _chosen; set { _chosen = value; Invalidate(); } }

    protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
    protected override void OnMouseLeave(EventArgs e) { _hover = false; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnGotFocus(EventArgs e) { Invalidate(); base.OnGotFocus(e); }
    protected override void OnLostFocus(EventArgs e) { Invalidate(); base.OnLostFocus(e); }
    protected override void OnMouseDown(MouseEventArgs e) { Focus(); base.OnMouseDown(e); }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        if (e.KeyCode is not (Keys.Space or Keys.Enter)) return;
        e.SuppressKeyPress = true;
        OnClick(EventArgs.Empty);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        var p = Palette;
        g.Clear(Theme.Panel);
        g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
        var r = new RectangleF(1, 1, Width - 2.5f, Height - 2.5f);
        Theme.FillRound(g, _hover ? Theme.Sel : Theme.Panel2, r, Theme.S(6));
        Theme.DrawRound(g, _chosen ? Theme.Acc2 : Focused ? Theme.Mut : Theme.Line, r, Theme.S(6), _chosen || Focused ? 2f : 1f);

        int pad = Theme.S(10), lh = Theme.S(18);
        var sample = new Rectangle(pad, pad, Width - 2 * pad, Theme.S(84));
        Theme.FillRound(g, p.Bg, sample, Theme.S(4));
        var code = Rectangle.Inflate(sample, -Theme.S(6), -Theme.S(6));
        Theme.FillRound(g, p.Panel, code, Theme.S(4));
        Theme.DrawRound(g, p.Line, code, Theme.S(4));
        (string Text, Color Color)[][] lines =
        [
            [("Step:", p.Lab)],
            [("  mov ", p.Acc2), ("ecx", p.Acc), (", ", p.Ink), ("100", p.Num)],
            [("  ret ", p.Acc2), ("; fim", p.Dim)],
        ];
        int y = code.Y + (code.Height - lh * lines.Length) / 2;
        using (var current = new SolidBrush(p.Cur)) g.FillRectangle(current, code.X + 1, y + lh, code.Width - 2, lh);
        foreach (var line in lines)
        {
            int x = code.X + Theme.S(8);
            foreach (var (text, color) in line)
            {
                Theme.Text(g, text, Theme.UiSmall, color, x, y + Theme.S(2));
                x += Theme.Measure(text, Theme.UiSmall).Width;
            }
            y += lh;
        }
        Theme.Text(g, (_chosen ? "● " : "○ ") + p.Title, Theme.UiBold, _chosen ? Theme.Acc2 : Theme.Ink, pad, sample.Bottom + Theme.S(8));
        Theme.Text(g, p.Description, Theme.UiTiny, Theme.Mut, new Rectangle(pad, sample.Bottom + Theme.S(26), Width - 2 * pad, Theme.S(16)));
    }
}
