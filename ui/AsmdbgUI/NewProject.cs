using System.ComponentModel;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Opcoes do novo projeto (P2), na forma que o servidor (new_project) recebe.</summary>
public sealed record NewProjectOptions(string Name, string Location, string[] Platforms, string MainLang, bool Wrapper,
    bool Sample, bool Git, bool Toml, string Kind = "cli")
{
    public string Root => Path.Combine(Location, Name);
}

/// <summary>Assistente "Novo projeto": nome, pasta, plataformas e as caixas de opcao. Pintado com os
/// controles do Theme; quem cria e o servidor (callback), o erro volta para a janela.</summary>
public sealed class NewProjectDialog : Form
{
    private static readonly Regex NameRe = new(@"^[A-Za-z_][A-Za-z0-9_-]{0,63}$");

    private readonly TextBox _name = new(), _dir = new();
    private readonly NeonButton _browse = new("…", ""), _win = new("", "Windows"), _linux = new("", "Linux"),
        _mainAsm = new("", "main em asm"), _mainC = new("", "main em C"), _wrapper = new("", "Wrapper C SysV"),
        _wrapperInfo = new("ⓘ", ""),
        _cli = new("", "CLI (console)"), _gui = new("", "GUI (SDL3)"),
        _sample = new("", "Exemplo"), _git = new("", "git init"), _toml = new("", "asmdbg.toml"),
        _create = new("✚", "Criar"), _cancel = new("", "Cancelar");
    private readonly Label _preview = new() { AutoSize = false }, _error = new() { AutoSize = false };
    private readonly Func<NewProjectOptions, Task<string?>> _createFn;
    private readonly List<(Label Label, Control Ctl)> _rows = [];

    /// <summary>Texto do botao de info ao lado do wrapper.</summary>
    public const string WrapperInfo =
        "O que é o wrapper C SysV\n\n" +
        "Windows e Linux chamam funções de jeitos diferentes: no Windows (Win64) os argumentos vão em RCX, RDX, R8, R9 " +
        "e quem chama reserva 32 bytes de shadow space; no Linux (SysV) vão em RDI, RSI, RDX, RCX, R8, R9, sem shadow space, " +
        "e os registradores preservados também mudam.\n\n" +
        "Com o wrapper, todo o asm do projeto é escrito em SysV nos dois sistemas. No Windows, as chamadas a funções de C " +
        "passam por funções *_sysv em wrapper/wrapper_sysv.c, que recebem os argumentos em SysV e chamam a função real em Win64; " +
        "esse arquivo só é compilado no Windows. No Linux o asm chama as funções direto.\n\n" +
        "Sem o wrapper, o asm usa a convenção de cada plataforma. Só vale com Windows marcado.";

    public NewProjectDialog(Func<NewProjectOptions, Task<string?>> create, string location)
    {
        _createFn = create;
        Text = "Novo projeto";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(640), Theme.S(470));
        _name.Text = "meu_projeto";
        _dir.Text = location;
        foreach (var b in new[] { _cli, _win, _linux, _mainAsm, _sample, _toml }) b.Active = true;
        var nameField = new Field(_name, Theme.S(300)) { BackColor = Theme.Panel };
        var dirField = new Field(_dir, Theme.S(440)) { BackColor = Theme.Panel };
        _browse.Width = Theme.S(34);
        Row("Nome", nameField);
        Row("Pasta", Flow(dirField, _browse));
        Row("Tipo", Flow(_cli, _gui));
        Row("Plataformas", Flow(_win, _linux));
        Row("main", Flow(_mainAsm, _mainC));
        _wrapperInfo.Width = Theme.S(28);
        Row("Opções", Flow(_wrapper, _wrapperInfo, _sample));
        Row("", Flow(_git, _toml));
        _preview.Font = Theme.UiSmall;
        _preview.ForeColor = Theme.Mut;
        _error.Font = Theme.UiSmall;
        _error.ForeColor = Theme.Err;
        Controls.AddRange([_preview, _error, _create, _cancel]);
        _win.Click += (_, _) => Toggle(_win);
        _linux.Click += (_, _) => Toggle(_linux);
        _cli.Click += (_, _) => { _cli.Active = true; _gui.Active = false; Changed(); };
        _gui.Click += (_, _) => { _gui.Active = true; _cli.Active = false; Changed(); };
        _mainAsm.Click += (_, _) => { _mainAsm.Active = true; _mainC.Active = false; Changed(); };
        _mainC.Click += (_, _) => { _mainC.Active = true; _mainAsm.Active = false; Changed(); };
        foreach (var b in new[] { _wrapper, _sample, _git, _toml }) b.Click += (_, _) => Toggle(b);
        _browse.Click += (_, _) =>
        {
            using var dlg = new FolderBrowserDialog { Description = "Pasta onde o projeto será criado", UseDescriptionForTitle = true, SelectedPath = _dir.Text };
            if (dlg.ShowDialog(this) == DialogResult.OK) _dir.Text = dlg.SelectedPath;
        };
        _name.TextChanged += (_, _) => Changed();
        foreach (var box in new[] { _name, _dir })
            box.KeyDown += async (_, e) =>
            {
                if (e.KeyCode == Keys.Enter && _create.Enabled) { e.SuppressKeyPress = true; await Submit(); }
                else if (e.KeyCode == Keys.Escape) { DialogResult = DialogResult.Cancel; Close(); }
            };
        _dir.TextChanged += (_, _) => Changed();
        _create.Click += async (_, _) => await Submit();
        _cancel.Click += (_, _) => { DialogResult = DialogResult.Cancel; Close(); };
        var tip = Theme.MakeToolTip();
        tip.SetToolTip(_wrapper, WrapperInfo);
        tip.SetToolTip(_wrapperInfo, WrapperInfo);
        _infoTip = tip;
        _wrapperInfo.Click += (_, _) => { if (InfoOpen) HideInfo(); else ShowInfo(); };
        Deactivate += (_, _) => HideInfo();
        Move += (_, _) => HideInfo();
        FormClosed += (_, _) => HideInfo();
        tip.SetToolTip(_sample, "Com exemplo: CLI imprime uma linha com puts; GUI abre uma janela em branco com o laço de eventos do SDL3. Sem: só o esqueleto (main que devolve 0), já ligado no CMake.");
        tip.SetToolTip(_gui, "SDL3 obtido pelo CMake: no Windows o pacote oficial para MinGW (SHA256 fixo, DLL copiada para o lado do exe); no Linux o do sistema ou, sem ele, o fonte oficial");
        tip.SetToolTip(_toml, "Grava o asmdbg.toml com a ABI do projeto (sem ele o asmdbg detecta sozinho)");
        HandleCreated += (_, _) => Theme.DarkTitleBar(this);
        Changed();
    }

    /// <summary>Resultado depois de Criar (null se cancelou).</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public NewProjectOptions? Result { get; private set; }

    public TextBox NameBox => _name;
    public TextBox DirBox => _dir;
    public NeonButton WindowsButton => _win;
    public NeonButton LinuxButton => _linux;
    public NeonButton MainCButton => _mainC;
    public NeonButton WrapperButton => _wrapper;
    public NeonButton WrapperInfoButton => _wrapperInfo;

    private ToolTip? _infoTip;
    private ClickOutside? _infoCloser;

    /// <summary>Info do wrapper aberta pelo clique (fecha ao clicar fora, Esc, de novo no ⓘ ou ao sair da janela).</summary>
    public bool InfoOpen => _infoCloser != null;

    private void ShowInfo()
    {
        if (_infoTip == null || InfoOpen) return;
        _infoTip.Show(WrapperInfo, _wrapperInfo, 0, _wrapperInfo.Height + Theme.S(4));
        _infoCloser = new ClickOutside(this);
        Application.AddMessageFilter(_infoCloser);
    }

    public void HideInfo()
    {
        if (_infoCloser == null) return;
        Application.RemoveMessageFilter(_infoCloser);
        _infoCloser = null;
        _infoTip?.Hide(_wrapperInfo);
    }

    /// <summary>Fecha a info em qualquer clique fora do ⓘ (o clique no ⓘ fica com o Click, que alterna) ou Esc.</summary>
    private sealed class ClickOutside(NewProjectDialog dlg) : IMessageFilter
    {
        public bool PreFilterMessage(ref Message m)
        {
            const int WM_KEYDOWN = 0x100, WM_LBUTTONDOWN = 0x201, WM_RBUTTONDOWN = 0x204, WM_MBUTTONDOWN = 0x207,
                WM_NCLBUTTONDOWN = 0xA1, WM_NCRBUTTONDOWN = 0xA4;
            bool click = m.Msg is WM_LBUTTONDOWN or WM_RBUTTONDOWN or WM_MBUTTONDOWN or WM_NCLBUTTONDOWN or WM_NCRBUTTONDOWN;
            if (click && !(m.Msg == WM_LBUTTONDOWN && m.HWnd == dlg._wrapperInfo.Handle)) dlg.BeginInvoke(dlg.HideInfo);
            else if (m.Msg == WM_KEYDOWN && (Keys)(int)m.WParam == Keys.Escape) { dlg.BeginInvoke(dlg.HideInfo); return true; }
            return false;
        }
    }
    public NeonButton SampleButton => _sample;
    public NeonButton GuiButton => _gui;
    public NeonButton CreateButton => _create;
    public string ErrorText => _error.Text;
    public string PreviewText => _preview.Text;

    private static FlowLayoutPanel Flow(params Control[] ctls)
    {
        var f = new FlowLayoutPanel { AutoSize = true, WrapContents = false, BackColor = Theme.Panel, Margin = Padding.Empty, Padding = Padding.Empty };
        f.Controls.AddRange(ctls);
        return f;
    }

    private void Row(string label, Control ctl)
    {
        var l = new Label { Text = label, AutoSize = false, Font = Theme.UiSmall, ForeColor = Theme.Mut, TextAlign = ContentAlignment.MiddleLeft };
        _rows.Add((l, ctl));
        Controls.Add(l);
        Controls.Add(ctl);
    }

    private void Toggle(NeonButton b)
    {
        b.Active = !b.Active;
        Changed();
    }

    public NewProjectOptions Current()
    {
        var plats = new List<string>();
        if (_win.Active) plats.Add("windows");
        if (_linux.Active) plats.Add("linux");
        return new NewProjectOptions(_name.Text.Trim(), _dir.Text.Trim(), [.. plats], _mainC.Active ? "c" : "asm",
            _wrapper.Active && _win.Active, _sample.Active, _git.Active, _toml.Active, _gui.Active ? "gui" : "cli");
    }

    /// <summary>Erro de preenchimento (o que o servidor tambem recusaria), ou null.</summary>
    public static string? Validate(NewProjectOptions o)
    {
        if (!NameRe.IsMatch(o.Name)) return "Nome: letras, números, _ ou -, começando por letra ou _.";
        if (o.Location.Length == 0) return "Escolha a pasta.";
        if (o.Platforms.Length == 0) return "Escolha Windows, Linux ou os dois.";
        if (Directory.Exists(o.Root) && Directory.EnumerateFileSystemEntries(o.Root).Any()) return $"A pasta {o.Root} já existe e não está vazia.";
        return null;
    }

    private void Changed()
    {
        _wrapper.Enabled = _win.Active;
        var o = Current();
        string abi = !o.Platforms.Contains("windows") ? "asm em SysV" : o.Wrapper ? "asm em SysV, wrappers C no Windows" : "asm na ABI da plataforma";
        _preview.Text = $"{o.Root}\n{(o.Kind == "gui" ? "GUI SDL3 · " : "")}{string.Join(" + ", o.Platforms.Select(p => p == "windows" ? "Windows (win64)" : "Linux (elf64, PIE)"))} · {abi}";
        _error.Text = Validate(o) ?? "";
        _create.Enabled = _error.Text.Length == 0;
    }

    public async Task Submit()
    {
        var o = Current();
        string? err = Validate(o) ?? await _createFn(o);
        if (err != null) { _error.Text = err; return; }
        Result = o;
        DialogResult = DialogResult.OK;
        if (Modal) Close();
    }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_rows == null) return;
        int x0 = Theme.S(20), lw = Theme.S(100), y = Theme.S(20);
        foreach (var (l, c) in _rows)
        {
            if (c is FlowLayoutPanel) c.Size = c.PreferredSize;   // Field mantem a propria largura
            int h = Math.Max(c.Height, Theme.S(30));
            l.Bounds = new Rectangle(x0, y, lw, h);
            c.Location = new Point(x0 + lw, y + (h - c.Height) / 2);
            y += h + Theme.S(10);
        }
        int w = ClientSize.Width - 2 * x0;
        _preview.Bounds = new Rectangle(x0, y + Theme.S(4), w, Theme.S(40));
        _error.Bounds = new Rectangle(x0, y + Theme.S(48), w, Theme.S(36));
        int by = ClientSize.Height - Theme.S(20) - _create.Height;
        _create.Location = new Point(ClientSize.Width - x0 - _create.Width, by);
        _cancel.Location = new Point(_create.Left - Theme.S(8) - _cancel.Width, by);
    }
}
