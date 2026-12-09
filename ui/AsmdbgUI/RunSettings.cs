using System.ComponentModel;
using System.Text;

namespace AsmdbgUI;

/// <summary>Linha de argumentos (como no terminal) &lt;-&gt; lista: espacos separam, aspas agrupam,
/// \" e uma aspa literal.</summary>
public static class ArgLine
{
    public static List<string> Split(string line)
    {
        var args = new List<string>();
        var cur = new StringBuilder();
        bool inQuote = false, any = false;
        for (int i = 0; i < line.Length; i++)
        {
            char c = line[i];
            if (c == '\\' && i + 1 < line.Length && line[i + 1] == '"') { cur.Append('"'); i++; any = true; }
            else if (c == '"') { inQuote = !inQuote; any = true; }
            else if (char.IsWhiteSpace(c) && !inQuote)
            {
                if (any) { args.Add(cur.ToString()); cur.Clear(); any = false; }
            }
            else { cur.Append(c); any = true; }
        }
        if (any) args.Add(cur.ToString());
        return args;
    }

    public static string Join(IEnumerable<string> args) =>
        string.Join(" ", args.Select(a => a.Length == 0 || a.Any(char.IsWhiteSpace) || a.Contains('"')
            ? "\"" + a.Replace("\"", "\\\"") + "\"" : a));
}

/// <summary>Argumentos e pasta de trabalho do programa (E3). Grava em .asmdbg/run.toml pelo servidor
/// (o asmdbg.toml nao e reescrito pela UI).</summary>
public sealed class RunSettingsDialog : Form
{
    private readonly TextBox _args = new(), _dir = new();
    private readonly NeonButton _browse = new("…", ""), _save = new("✓", "Salvar"), _cancel = new("", "Cancelar");
    private readonly Label _info = new() { AutoSize = false }, _error = new() { AutoSize = false };
    private readonly Func<List<string>, string, Task<string?>> _saveFn;
    private readonly Field _argsField, _dirField;

    public RunSettingsDialog(IEnumerable<string> args, string workdir, string effectiveCwd, Func<List<string>, string, Task<string?>> save)
    {
        _saveFn = save;
        Text = "Execução do programa";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(640), Theme.S(250));
        _args.Text = ArgLine.Join(args);
        _dir.Text = workdir;
        _dir.PlaceholderText = "(pasta do executável)";
        _argsField = new Field(_args, Theme.S(500)) { BackColor = Theme.Panel };
        _dirField = new Field(_dir, Theme.S(460)) { BackColor = Theme.Panel };
        _browse.Width = Theme.S(34);
        _info.Font = _error.Font = Theme.UiSmall;
        _info.ForeColor = Theme.Mut;
        _error.ForeColor = Theme.Err;
        _info.Text = $"Hoje roda em: {effectiveCwd}\nSalvo em .asmdbg/run.toml (vale por cima de args/workdir do asmdbg.toml).";
        Controls.AddRange([_argsField, _dirField, _browse, _info, _error, _save, _cancel]);
        _browse.Click += (_, _) =>
        {
            using var dlg = new FolderBrowserDialog { Description = "Pasta de trabalho do programa", UseDescriptionForTitle = true, SelectedPath = _dir.Text };
            if (dlg.ShowDialog(this) == DialogResult.OK) _dir.Text = dlg.SelectedPath;
        };
        _save.Click += async (_, _) => await Submit();
        _cancel.Click += (_, _) => { DialogResult = DialogResult.Cancel; Close(); };
        foreach (var box in new[] { _args, _dir })
            box.KeyDown += async (_, e) =>
            {
                if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; await Submit(); }
                else if (e.KeyCode == Keys.Escape) { DialogResult = DialogResult.Cancel; Close(); }
            };
        HandleCreated += (_, _) => Theme.DarkTitleBar(this);
    }

    public TextBox ArgsBox => _args;
    public TextBox DirBox => _dir;
    public string ErrorText => _error.Text;

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public List<string>? SavedArgs { get; private set; }

    public async Task Submit()
    {
        var args = ArgLine.Split(_args.Text);
        string? err = await _saveFn(args, _dir.Text.Trim());
        if (err != null) { _error.Text = err; return; }
        SavedArgs = args;
        DialogResult = DialogResult.OK;
        if (Modal) Close();
    }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_argsField == null) return;
        int x0 = Theme.S(20), lw = Theme.S(100), y = Theme.S(22);
        _argsField.Location = new Point(x0 + lw, y);
        _dirField.Location = new Point(x0 + lw, y + Theme.S(44));
        _browse.Location = new Point(_dirField.Right + Theme.S(6), _dirField.Top);
        _info.Bounds = new Rectangle(x0, y + Theme.S(88), ClientSize.Width - 2 * x0, Theme.S(40));
        _error.Bounds = new Rectangle(x0, y + Theme.S(130), ClientSize.Width - 2 * x0, Theme.S(22));
        int by = ClientSize.Height - Theme.S(16) - _save.Height;
        _save.Location = new Point(ClientSize.Width - x0 - _save.Width, by);
        _cancel.Location = new Point(_save.Left - Theme.S(8) - _cancel.Width, by);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        base.OnPaint(e);
        int x0 = Theme.S(20), y = Theme.S(22);
        Theme.Text(e.Graphics, "Argumentos", Theme.UiSmall, Theme.Mut, new Rectangle(x0, y, Theme.S(100), _argsField.Height));
        Theme.Text(e.Graphics, "Pasta", Theme.UiSmall, Theme.Mut, new Rectangle(x0, y + Theme.S(44), Theme.S(100), _dirField.Height));
    }
}
