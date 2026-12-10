namespace AsmdbgSetup;

/// <summary>Janela do instalador: pasta, atalho, progresso; ou desinstalar.</summary>
public sealed class SetupForm : Form
{
    private static readonly Color Bg = Color.FromArgb(0x12, 0x07, 0x26), Ink = Color.FromArgb(0xf2, 0xe9, 0xff),
        Mut = Color.FromArgb(0xb9, 0xa9, 0xdc), Acc = Color.FromArgb(0x22, 0xe4, 0xff), Field = Color.FromArgb(0x17, 0x0a, 0x31);
    private readonly bool _uninstall;
    private readonly TextBox _dir = new();
    private readonly CheckBox _shortcut = new() { Text = "Criar atalho no Menu Iniciar", Checked = true, AutoSize = true };
    private readonly CheckBox _purge = new() { Text = "Apagar também as ferramentas e a documentação baixadas (%LOCALAPPDATA%\\asmdbg)", AutoSize = true };
    private readonly CheckBox _launch = new() { Text = "Abrir o asmdbg ao terminar", Checked = true, AutoSize = true };
    private readonly ProgressBar _bar = new() { Minimum = 0, Maximum = 100 };
    private readonly Label _status = new() { AutoSize = false };
    private readonly Button _go = new(), _cancel = new() { Text = "Fechar" }, _browse = new() { Text = "…" };

    public SetupForm(bool uninstall, string dir)
    {
        _uninstall = uninstall;
        Text = uninstall ? "Desinstalar o asmdbg" : $"Instalar o asmdbg {Installer.Version}";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new Size(620, 300);
        BackColor = Bg;
        ForeColor = Ink;
        Font = new Font("Segoe UI", 10f);
        var title = new Label { Text = uninstall ? "Remover o asmdbg deste usuário" : "asmdbg — depurador e analisador NASM + C",
            Font = new Font("Segoe UI Semibold", 14f), AutoSize = true, Location = new Point(20, 16), ForeColor = Ink };
        var info = new Label { AutoSize = false, Location = new Point(20, 52), Size = new Size(580, 44), ForeColor = Mut,
            Text = uninstall ? "Remove o programa, o atalho e a entrada em Aplicativos. Os seus projetos não são tocados."
                             : "Instala só para este usuário (sem administrador). Compilador, depurador, CMake e NASM são baixados " +
                               "na primeira compilação, com versão e SHA256 fixos." };
        _dir.Text = dir;
        _dir.Location = new Point(20, 106);
        _dir.Size = new Size(540, 26);
        _dir.BackColor = Field;
        _dir.ForeColor = Ink;
        _dir.BorderStyle = BorderStyle.FixedSingle;
        _dir.ReadOnly = uninstall;
        _browse.Location = new Point(566, 105);
        _browse.Size = new Size(34, 28);
        _browse.Visible = !uninstall;
        _shortcut.Location = new Point(20, 144);
        _launch.Location = new Point(20, 172);
        _purge.Location = new Point(20, 144);
        _shortcut.Visible = _launch.Visible = !uninstall;
        _purge.Visible = uninstall;
        _bar.Location = new Point(20, 208);
        _bar.Size = new Size(580, 14);
        _status.Location = new Point(20, 226);
        _status.Size = new Size(580, 22);
        _status.ForeColor = Mut;
        _go.Text = uninstall ? "Desinstalar" : "Instalar";
        _go.Location = new Point(410, 256);
        _go.Size = new Size(110, 32);
        _cancel.Location = new Point(526, 256);
        _cancel.Size = new Size(74, 32);
        foreach (var b in new[] { _go, _cancel, _browse }) { b.FlatStyle = FlatStyle.Flat; b.FlatAppearance.BorderColor = Acc; b.BackColor = Field; b.ForeColor = Ink; }
        foreach (var c in new Control[] { _shortcut, _launch, _purge }) c.ForeColor = Ink;
        Controls.AddRange([title, info, _dir, _browse, _shortcut, _launch, _purge, _bar, _status, _go, _cancel]);
        _browse.Click += (_, _) =>
        {
            using var dlg = new FolderBrowserDialog { Description = "Pasta da instalação", UseDescriptionForTitle = true, SelectedPath = _dir.Text };
            if (dlg.ShowDialog(this) == DialogResult.OK) _dir.Text = Path.Combine(dlg.SelectedPath, "asmdbg");
        };
        _cancel.Click += (_, _) => Close();
        _go.Click += async (_, _) => await Run();
        AcceptButton = _go;
        var tip = new ToolTip();
        tip.SetToolTip(_browse, "Escolher a pasta da instalação");
        tip.SetToolTip(_dir, "Pasta da instalação");
        HandleCreated += (_, _) => { int on = 1; DwmSetWindowAttribute(Handle, 20, ref on, sizeof(int)); };   // barra de titulo escura
        Shown += (_, _) => _go.Focus();
        if (!uninstall && Installer.Payload() == null) { _go.Enabled = false; _status.Text = "este executável não tem o pacote embutido (gere com tools/build_dist.py)"; }
    }

    [System.Runtime.InteropServices.DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);

    private async Task Run()
    {
        _go.Enabled = _browse.Enabled = false;
        string dir = _dir.Text.Trim();
        try
        {
            if (_uninstall)
            {
                _status.Text = "removendo…";
                bool purge = _purge.Checked;
                await Task.Run(() => Installer.Uninstall(dir, purge));
                _bar.Value = 100;
                _status.Text = "asmdbg removido.";
            }
            else
            {
                bool sc = _shortcut.Checked;
                await Task.Run(() => Installer.Install(dir, sc, (pct, file) => BeginInvoke(() => { _bar.Value = pct; _status.Text = file; })));
                _status.Text = "instalado em " + dir;
                if (_launch.Checked)
                {
                    System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(Path.Combine(dir, "AsmdbgUI.exe")) { UseShellExecute = true, WorkingDirectory = dir });
                    Close();
                }
            }
            _cancel.Text = "Concluir";
        }
        catch (Exception ex)
        {
            _status.Text = "falhou: " + ex.Message;
            _go.Enabled = _browse.Enabled = true;
        }
    }
}
