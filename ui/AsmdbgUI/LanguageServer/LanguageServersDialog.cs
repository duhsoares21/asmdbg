using System.Diagnostics;

namespace AsmdbgUI;

/// <summary>"Language servers" (menu ☰ ou clique na barra de status): o que cada linguagem usa, instalar o server
/// com um clique, trocar o comando, desligar e reiniciar. Cada mudanca ja grava.</summary>
public sealed class LanguageServersDialog : Form
{
    private const string Intro = "Programas que dão autocompletar, erros, dica do mouse e F12 no Modo Editor. O asmdbg usa o comando que você definir; sem ele, o que ele mesmo instalou ou o que estiver no PATH.";
    private readonly NeonGrid _grid = new();
    private readonly TextBox _command = new();
    private readonly Field _commandField;
    private readonly NeonButton _save = new("✓", "Salvar comando"), _toggle = new("", "Desligar"), _download = new("⬇", "Baixar"), _restart = new("↻", "Reiniciar"), _close = new("", "Fechar");
    private readonly Label _intro = new() { AutoSize = false, Text = Intro }, _note = new() { AutoSize = false };
    private readonly LanguageServerHost? _host;
    private readonly Func<string, Action<string>, Task<bool>> _install;
    private IReadOnlyList<ServerDownload> _downloads = [];
    private string _message = "";
    private bool _installing;

    /// <param name="host">Servers da pasta aberta; null fora do Modo Editor.</param>
    /// <param name="install">Roda 'asmdbg servers install CHAVE', com cada linha do andamento.</param>
    public LanguageServersDialog(LanguageServerHost? host, string? selected, Func<string, Action<string>, Task<bool>> install)
    {
        (_host, _install) = (host, install);
        Text = "Language servers";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        KeyPreview = true;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(860), Theme.S(560));
        _grid.AddColumn("Linguagem", 190);
        _grid.AddColumn("Server", 190);
        _grid.AddColumn("Estado", 150);
        _grid.AddColumn("Programa", 260, flex: true);
        _commandField = new Field(_command, Theme.S(400)) { BackColor = Theme.Panel };
        foreach (var label in new[] { _intro, _note })
        {
            label.Font = Theme.UiSmall;
            label.ForeColor = Theme.Mut;
            label.UseMnemonic = false;
        }
        Controls.AddRange([_intro, _grid, _commandField, _save, _toggle, _download, _restart, _note, _close]);
        _grid.SelectedIndexChanged += (_, _) => { _message = ""; ShowSelected(); };
        _save.Click += (_, _) => SaveCommand();
        _command.KeyDown += (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; SaveCommand(); } };
        _toggle.Click += (_, _) => ToggleOff();
        _restart.Click += (_, _) => { if (Selected is { } s) { _host?.Restart(s); Reload(); } };
        _download.Click += async (_, _) => { if (PageOfSelected is { } page) OpenPage(page); else await Download(); };
        _close.Click += (_, _) => Close();
        KeyDown += (_, e) => { if (e.KeyCode == Keys.Escape) Close(); };
        HandleCreated += (_, _) => Theme.TitleBar(this);
        if (host != null) host.Changed += OnHostChanged;
        Disposed += (_, _) => { if (host != null) host.Changed -= OnHostChanged; };
        Reload(selected ?? ServerCatalog.All[0].Key);
        Loading = LoadDownloads();
    }

    public Task Loading { get; private set; }
    public NeonGrid Grid => _grid;
    public TextBox CommandBox => _command;
    public string Note => _note.Text;
    internal NeonButton DownloadButton => _download;
    /// <summary>Abre uma pagina no navegador (os testes trocam).</summary>
    internal Action<string> OpenPage = page => Process.Start(new ProcessStartInfo(page) { UseShellExecute = true })?.Dispose();
    private ServerInfo? Selected => _grid.SelectedRow?.Tag as ServerInfo;
    private ServerDownload? DownloadOf(ServerInfo? s) => _downloads.FirstOrDefault(d => d.Key == s?.Download);

    /// <summary>O que o asmdbg nao instala: o SDK que falta, ou o server que vem com o SDK da linguagem. Null = da para instalar.</summary>
    private string? PageOfSelected => DownloadOf(Selected) is { } d ? d.Needs != null ? d.NeedsUrl : null
        : Selected is { Site.Length: > 0 } s ? s.Site : null;

    private async Task LoadDownloads()
    {
        _downloads = await ServerCatalog.LoadDownloads();
        if (!IsDisposed) Reload();
    }

    private void OnHostChanged() => Reload();

    private void Reload(string? select = null)
    {
        select ??= Selected?.Key;
        string typed = _command.Text;
        var rows = ServerCatalog.Listed.Select(Row).ToList();
        // muda a cada % da indexacao: sem diferenca nas linhas, a rolagem e a selecao ficam onde estao
        if (_grid.Rows.Count == rows.Count && _grid.Rows.Zip(rows).All(p => p.First.Cells.SequenceEqual(p.Second.Cells)) && select == Selected?.Key) { ShowButtons(); return; }
        bool same = select == Selected?.Key;
        _grid.SetRows(rows);
        _grid.SelectedIndex = rows.FindIndex(r => ((ServerInfo)r.Tag!).Key == select);
        if (same) _command.Text = typed;
    }

    private GridRow Row(ServerInfo s)
    {
        var choice = Theme.ServerChoiceOf(s.Key);
        var client = _host?.Clients.FirstOrDefault(c => c.Server == s);
        var found = client?.Command ?? ServerCatalog.Find(s, choice, _downloads);
        string name = found != null ? Path.GetFileNameWithoutExtension(found.File) : s.Program;
        var (state, color) = choice is { Off: true } ? ("desligado", Theme.Dim)
            : client != null ? (client.StateText, client.State == ServerState.Stopped ? Theme.Err : Theme.Ok)
            : found != null ? ("instalado", Theme.Mut)
            : choice is { Command.Length: > 0 } ? ("não encontrado", Theme.Err)
            : s.Program.Length > 0 ? ("não instalado", Theme.Dim) : ("", Theme.Dim);
        string program = found != null ? $"{found.File}  ({found.Origin})" : choice?.Command ?? "";
        return new GridRow(s.Title, name, state, program) { Tag = s, CellFore = [null, Theme.Mut, color, Theme.Dim] };
    }

    private void ShowSelected()
    {
        if (Selected is { } s)
        {
            _command.Text = Theme.ServerChoiceOf(s.Key)?.Command ?? "";
            _command.PlaceholderText = s.Commands.Length > 0 ? $"automático: {string.Join("  ou  ", s.Commands)}" : "programa e argumentos, falando LSP pela entrada e saída padrão";
        }
        ShowButtons();
    }

    private void ShowButtons()
    {
        var s = Selected;
        var choice = s == null ? null : Theme.ServerChoiceOf(s.Key);
        var client = s == null ? null : _host?.Clients.FirstOrDefault(c => c.Server == s);
        var download = DownloadOf(s);
        _save.Enabled = _toggle.Enabled = s != null;
        _toggle.SetLabel("", choice is { Off: true } ? "Ligar" : "Desligar");
        _restart.Enabled = client != null;
        _download.Visible = download != null || PageOfSelected != null;
        _download.Enabled = !_installing && download is not { Path: not null };
        if (download is { Needs: { } sdk }) _download.SetLabel("↗", "Baixar o " + sdk);
        else if (download != null) _download.SetLabel("⬇", download.Path != null ? "Já instalado" : $"Baixar e instalar ({ToolsPanel.Human(download.Size)})");
        else _download.SetLabel("↗", "Abrir a página");
        _note.Text = _message.Length > 0 ? _message
            : client is { State: ServerState.Stopped } ? $"{client.Name} parou: {client.Failure}. As últimas mensagens dele estão na aba Saída."
            : s == null ? ""
            : download != null ? $"{download.Key} {download.Version}, licença {download.License}; {Source(download)}" + (s.Install.Length > 0 ? " " + s.Install : "")
            : s.Site.Length > 0 ? "Instalação por sua conta: " + s.Install
            : s.Install;
        // o caminho inteiro nao cabe na lista
        if (_message.Length == 0 && s != null && (client?.Command ?? ServerCatalog.Find(s, choice, _downloads)) is { } used) _note.Text += $"\nPrograma: {used.File} ({used.Origin})";
        PerformLayout();
    }

    private static string Source(ServerDownload d) => d switch
    {
        { Needs: { } sdk } => $"é instalado com o {sdk}, que não foi achado neste computador.",
        { Manager: "npm" } => "versão fixa, do npm, com um Node.js só do asmdbg. Não mexe no Node.js nem no npm que você tiver.",
        { Manager.Length: > 0 } => $"versão fixa, instalada com o {d.Manager} deste computador, na pasta do asmdbg.",
        _ => "versão e SHA256 fixos, do projeto oficial.",
    };

    internal void SaveCommand()
    {
        if (Selected is not { } s) return;
        string text = _command.Text.Trim();
        if (text.Length > 0 && ServerCatalog.Parse(text, "") == null)
        {
            _message = "Programa não encontrado: use o caminho completo (entre aspas se tiver espaços) ou um nome que esteja no PATH.";
            ShowButtons();
            return;
        }
        Apply(s, new ServerChoice { Command = text, Off = Theme.ServerChoiceOf(s.Key)?.Off ?? false });
        _message = text.Length > 0 ? "Comando salvo." : "Voltou ao automático.";
        ShowButtons();
    }

    internal void ToggleOff()
    {
        if (Selected is not { } s) return;
        var old = Theme.ServerChoiceOf(s.Key);
        Apply(s, new ServerChoice { Command = old?.Command ?? "", Off = !(old?.Off ?? false) });
    }

    private void Apply(ServerInfo s, ServerChoice choice)
    {
        Theme.SetServerChoice(s.Key, choice);
        _host?.Restart(s);
        Reload();
    }

    internal async Task Download()
    {
        if (Selected is not { Download: { } key } s || _installing) return;
        _installing = true;
        _message = "baixando…";
        ShowButtons();
        string last = "";
        bool ok = await _install(key, line => { last = line; if (!IsDisposed) { _message = line; ShowButtons(); } });
        // o arquivo aberto liga ao server mesmo se a janela ja foi fechada
        if (_host != null) await _host.Refresh();
        if (IsDisposed) return;
        _installing = false;
        string message = ok ? $"{key} instalado." : $"Não deu certo: {last} O resto está na aba Saída.";
        await LoadDownloads();
        _message = message;
        ShowButtons();
    }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_commandField == null) return;
        int x = Theme.S(20), w = ClientSize.Width - 2 * x, gap = Theme.S(8), y = Theme.S(58);
        int bottom = ClientSize.Height - Theme.S(16) - _close.Height;
        int field = bottom - Theme.S(112);
        _intro.Bounds = new Rectangle(x, Theme.S(12), w, Theme.S(40));
        _grid.Bounds = new Rectangle(x, y, w, field - y - Theme.S(30));
        _commandField.Bounds = new Rectangle(x, field, w - _save.Width - gap, _commandField.Height);
        _save.Location = new Point(_commandField.Right + gap, field);
        _note.Bounds = new Rectangle(x, field + Theme.S(40), w, Theme.S(58));
        int left = x;
        foreach (var b in new[] { _download, _toggle, _restart }.Where(b => b.Visible)) { b.Location = new Point(left, bottom); left = b.Right + gap; }
        _close.Location = new Point(ClientSize.Width - x - _close.Width, bottom);
        Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        base.OnPaint(e);
        Theme.Text(e.Graphics, "Comando" + (Selected is { } s ? " para " + s.Title : ""), Theme.UiSmall, Theme.Mut, Theme.S(20), _commandField.Top - Theme.S(20));
        using var pen = new Pen(Theme.Line);
        e.Graphics.DrawRectangle(pen, _grid.Left - 1, _grid.Top - 1, _grid.Width + 1, _grid.Height + 1);
    }
}
