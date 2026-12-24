using System.ComponentModel;

namespace AsmdbgUI;

/// <summary>Aba Terminal da parte de baixo: uma faixa com os terminais abertos, + (shell padrao) e ▾ (escolher).
/// Todo terminal abre na pasta do projeto.</summary>
internal sealed class TerminalPanel : NeonControl
{
    private readonly Func<string?> _folder;
    private readonly NeonTabs _tabs = new() { Dock = DockStyle.Fill, Closable = true, Visible = false };
    private readonly NeonButton _new = new("", "+"), _pick = new("", "▾");
    private readonly ToolTip _tip = Theme.MakeToolTip();

    /// <summary>`folder` da a pasta do projeto aberto, ou null.</summary>
    public TerminalPanel(Func<string?> folder)
    {
        _folder = folder;
        foreach (var button in new[] { _pick, _new })
        {
            button.Height = Theme.S(22);
            Controls.Add(button);
        }
        Controls.Add(_tabs); // depois dos botoes: eles ficam por cima da faixa
        _tabs.RightInset = _new.Width + _pick.Width + Theme.S(10);
        _tabs.CloseRequested += items => { foreach (var item in items) Close((TerminalView)item.Content); };
        // clicar numa aba leva o teclado para o terminal dela
        _tabs.MouseUp += (_, e) => { if (e.Button == MouseButtons.Left) Current?.Focus(); };
        _new.Click += (_, _) => OpenNew();
        _pick.Click += (_, _) => ShowShellMenu();
        _tip.SetToolTip(_new, "Novo terminal na pasta do projeto (Ctrl+Shift+')");
        _tip.SetToolTip(_pick, "Escolher o shell do novo terminal");
        Disposed += (_, _) => _tip.Dispose();
    }

    /// <summary>Texto para a barra de status ou aviso.</summary>
    public event Action<string>? Status;
    /// <summary>O ultimo terminal fechou com o teclado nele.</summary>
    public event Action? LeaveRequested;

    internal NeonTabs Tabs => _tabs;
    internal IEnumerable<TerminalView> Views => _tabs.Items.Select(item => (TerminalView)item.Content);
    internal TerminalView? Current => _tabs.Selected?.Content as TerminalView;

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_pick == null) return; // chamado pelo construtor base
        int y = (NeonTabs.HeaderH - _new.Height) / 2;
        _pick.Location = new Point(Width - Theme.S(5) - _pick.Width, y);
        _new.Location = new Point(_pick.Left - Theme.S(3) - _new.Width, y);
    }

    /// <summary>O painel foi mostrado: teclado no terminal atual, abrindo o primeiro se nao ha nenhum.</summary>
    public void Activate()
    {
        if (Current is { } view) view.Focus();
        else OpenNew();
    }

    /// <summary>Abre um terminal; sem `shell`, o primeiro instalado.</summary>
    public void OpenNew(TerminalShell? shell = null)
    {
        if (_folder() is not { } folder) { Status?.Invoke("terminal: abra um projeto primeiro"); return; }
        shell ??= TerminalShells.Find().FirstOrDefault();
        if (shell == null) { Status?.Invoke("terminal: nenhum shell encontrado"); return; }
        var view = new TerminalView(shell, folder);
        _tabs.Visible = true;
        var item = _tabs.Add(FreeName(shell.Name), view);
        item.Tip = $"{shell.Name} em {folder}";
        _tabs.Select(item); // ja no tamanho certo, para o shell nao redesenhar logo ao abrir
        view.Status += text => Status?.Invoke(text);
        view.CloseRequested += () => Close(view);
        view.Exited += () => { if (view.ExitCode == 0) Close(view); }; // com erro fica aberto, para dar para ler
        try { view.Start(); }
        catch (Win32Exception ex)
        {
            Close(view);
            Status?.Invoke($"terminal: {shell.Name} não abriu: {ex.Message}");
            return;
        }
        view.Focus();
    }

    /// <summary>"CMD", "CMD 2", "CMD 3"...</summary>
    private string FreeName(string name)
    {
        var used = _tabs.Items.Select(item => item.Text).ToHashSet();
        string free = name;
        for (int n = 2; used.Contains(free); n++) free = $"{name} {n}";
        return free;
    }

    public void Close(TerminalView view)
    {
        if (_tabs.Items.FirstOrDefault(item => item.Content == view) is not { } item) return;
        bool hadKeyboard = view.ContainsFocus;
        _tabs.Remove(item);
        view.Dispose();
        if (_tabs.Items.Count == 0) { _tabs.Visible = false; Invalidate(); }
        if (!hadKeyboard) return;
        if (Current is { } next) next.Focus();
        else LeaveRequested?.Invoke();
    }

    /// <summary>Outro projeto aberto: os terminais de antes continuam com o que estao rodando, e a aba passa a dizer
    /// de que pasta eles sao.</summary>
    public void ProjectChanged()
    {
        string? folder = _folder();
        foreach (var item in _tabs.Items)
        {
            var view = (TerminalView)item.Content;
            string name = item.Text.Split(FolderMark)[0];
            bool here = string.Equals(view.Folder, folder, StringComparison.OrdinalIgnoreCase);
            item.Text = here ? name : name + FolderMark + Path.GetFileName(Path.TrimEndingDirectorySeparator(view.Folder));
            _tabs.Refresh(item);
        }
        Invalidate();
    }

    private const string FolderMark = " · ";

    public ContextMenuStrip BuildShellMenu()
    {
        var menu = Theme.MakeMenu();
        foreach (var shell in TerminalShells.Find()) menu.Items.Add(shell.Name, null, (_, _) => OpenNew(shell));
        return menu;
    }

    private void ShowShellMenu()
    {
        var menu = BuildShellMenu();
        menu.Closed += (_, _) => BeginInvoke(menu.Dispose);
        menu.Show(_pick, new Point(_pick.Width, _pick.Height), ToolStripDropDownDirection.BelowLeft);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        e.Graphics.Clear(Theme.Panel);
        string text = _folder() == null ? "Abra um projeto para usar o terminal: ele abre na pasta do projeto."
            : "Nenhum terminal aberto. O botão + abre um na pasta do projeto.";
        Theme.Text(e.Graphics, text, Theme.Ui, Theme.Mut, ClientRectangle, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
    }
}
