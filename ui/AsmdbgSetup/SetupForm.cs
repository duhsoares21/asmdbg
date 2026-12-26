namespace AsmdbgSetup;

/// <summary>Janela do instalador: pasta, atalho, aceite da EULA, progresso. Desinstalar e o uninstall.exe instalado.</summary>
public sealed class SetupForm : Form
{
    private static readonly Color Bg = Color.FromArgb(0x12, 0x07, 0x26), Ink = Color.FromArgb(0xf2, 0xe9, 0xff),
        Mut = Color.FromArgb(0xb9, 0xa9, 0xdc), Acc = Color.FromArgb(0x22, 0xe4, 0xff), Field = Color.FromArgb(0x17, 0x0a, 0x31);
    private readonly TextBox _dir = new();
    private readonly CheckBox _shortcut = new() { Text = "Criar atalho no Menu Iniciar", Checked = true, AutoSize = true };
    private readonly CheckBox _launch = new() { Text = "Abrir o asmdbg ao terminar", Checked = true, AutoSize = true };
    private readonly CheckBox _accept = new() { Text = "Li e aceito a", AutoSize = true };
    private readonly LinkLabel _eula = new() { Text = "EULA do asmdbg", AutoSize = true };
    private readonly bool _hasPayload = Installer.Payload() != null;
    private bool _installing;
    private readonly ProgressBar _bar = new() { Minimum = 0, Maximum = 100 };
    private readonly Label _status = new() { AutoSize = false };
    private readonly Button _go = new(), _cancel = new() { Text = "Fechar" }, _browse = new() { Text = "…" };

    public SetupForm(string dir)
    {
        Text = $"Instalar o asmdbg {Installer.Version}";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new Size(620, 328);
        BackColor = Bg;
        ForeColor = Ink;
        Font = new Font("Segoe UI", 10f);
        var title = new Label { Text = "asmdbg — depurador e analisador NASM + C",
            Font = new Font("Segoe UI Semibold", 14f), AutoSize = true, Location = new Point(20, 16), ForeColor = Ink };
        var info = new Label { AutoSize = false, Location = new Point(20, 52), Size = new Size(580, 44), ForeColor = Mut,
            Text = "Instala só para este usuário (sem administrador). Compilador, depurador, CMake e NASM são baixados " +
                   "na primeira compilação, com versão e SHA256 fixos." };
        _dir.Text = dir;
        _dir.Location = new Point(20, 106);
        _dir.Size = new Size(540, 26);
        _dir.BackColor = Field;
        _dir.ForeColor = Ink;
        _dir.BorderStyle = BorderStyle.FixedSingle;
        _browse.Location = new Point(566, 105);
        _browse.Size = new Size(34, 28);
        _shortcut.Location = new Point(20, 144);
        _launch.Location = new Point(20, 172);
        _accept.Location = new Point(20, 200);
        _eula.LinkColor = _eula.ActiveLinkColor = _eula.VisitedLinkColor = Acc;
        _bar.Location = new Point(20, 236);
        _bar.Size = new Size(580, 14);
        _status.Location = new Point(20, 254);
        _status.Size = new Size(580, 22);
        _status.ForeColor = Mut;
        _go.Text = "Instalar";
        _go.Location = new Point(410, 284);
        _go.Size = new Size(110, 32);
        _cancel.Location = new Point(526, 284);
        _cancel.Size = new Size(74, 32);
        foreach (var b in new[] { _go, _cancel, _browse }) { b.FlatStyle = FlatStyle.Flat; b.FlatAppearance.BorderColor = Acc; b.BackColor = Field; b.ForeColor = Ink; }
        foreach (var c in new Control[] { _shortcut, _launch, _accept }) c.ForeColor = Ink;
        Controls.AddRange([title, info, _dir, _browse, _shortcut, _launch, _accept, _eula, _bar, _status, _go, _cancel]);
        _eula.Location = new Point(_accept.Right, _accept.Top + 1);
        _browse.Click += (_, _) =>
        {
            using var dlg = new FolderBrowserDialog { Description = "Pasta da instalação", UseDescriptionForTitle = true, SelectedPath = _dir.Text };
            if (dlg.ShowDialog(this) == DialogResult.OK) _dir.Text = Path.Combine(dlg.SelectedPath, "asmdbg");
        };
        _cancel.Click += (_, _) => Close();
        _go.Click += async (_, _) => await Run();
        _accept.CheckedChanged += (_, _) => UpdateGo();
        _eula.LinkClicked += (_, _) => { using var dlg = EulaWindow(); dlg.ShowDialog(this); };
        AcceptButton = _go;
        var tip = new ToolTip();
        tip.SetToolTip(_browse, "Escolher a pasta da instalação");
        tip.SetToolTip(_dir, "Pasta da instalação");
        HandleCreated += (_, _) => { int on = 1; DwmSetWindowAttribute(Handle, 20, ref on, sizeof(int)); };   // barra de titulo escura
        Shown += (_, _) => _accept.Focus();
        UpdateGo();
        if (!_hasPayload) { _status.Text = "este executável não tem o pacote embutido (gere com tools/build_dist.py)"; }
    }

    // so instala com a EULA aceita
    private void UpdateGo() => _go.Enabled = CanInstall(_hasPayload, _accept.Checked, _installing);

    internal static bool CanInstall(bool hasPayload, bool accepted, bool installing) => hasPayload && accepted && !installing;

    /// <summary>O LICENSE.md embutido, com as quebras de linha que o TextBox entende.</summary>
    internal static string EulaText()
    {
        using var stream = typeof(SetupForm).Assembly.GetManifestResourceStream("LICENSE.md")!;
        using var reader = new StreamReader(stream);
        var lines = reader.ReadToEnd().ReplaceLineEndings("\n").Split('\n').Select(l => l.TrimStart('#').TrimStart());
        return string.Join("\r\n", lines);
    }

    internal static Form EulaWindow()
    {
        var text = new TextBox
        {
            Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical, Dock = DockStyle.Fill, WordWrap = true,
            BorderStyle = BorderStyle.None, BackColor = Field, ForeColor = Ink, Text = EulaText(),
        };
        var form = new Form
        {
            Text = "EULA do asmdbg", StartPosition = FormStartPosition.CenterParent, AutoScaleMode = AutoScaleMode.Dpi,
            ClientSize = new Size(680, 520), MinimizeBox = false, ShowInTaskbar = false, ShowIcon = false, KeyPreview = true,
            Font = new Font("Segoe UI", 10f), BackColor = Field, Padding = new Padding(14),
        };
        form.Controls.Add(text);
        form.KeyDown += (_, e) => { if (e.KeyCode == Keys.Escape) form.Close(); };
        form.Shown += (_, _) => text.Select(0, 0);
        return form;
    }

    [System.Runtime.InteropServices.DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);

    private async Task Run()
    {
        _installing = true;
        _accept.Enabled = _browse.Enabled = false;
        UpdateGo();
        string dir = _dir.Text.Trim();
        try
        {
            bool sc = _shortcut.Checked;
            await Task.Run(() => Installer.Install(dir, sc, (pct, file) => BeginInvoke(() => { _bar.Value = pct; _status.Text = file; })));
            _status.Text = "instalado em " + dir;
            if (_launch.Checked)
            {
                System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(Path.Combine(dir, "AsmdbgUI.exe")) { UseShellExecute = true, WorkingDirectory = dir });
                Close();
            }
            _cancel.Text = "Concluir";
        }
        catch (Exception ex)
        {
            _status.Text = "falhou: " + ex.Message;
            _installing = false;
            _accept.Enabled = _browse.Enabled = true;
            UpdateGo();
        }
    }
}
