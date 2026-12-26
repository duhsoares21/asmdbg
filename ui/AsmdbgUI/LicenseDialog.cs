using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>"Licença" (menu ☰): o estado, digitar a chave, confirmar, desativar e o arquivo de licença. So existe
/// no programa vendido no site; o texto do estado vem pronto do nucleo (core/license).</summary>
public sealed class LicenseDialog : Form
{
    /// <summary>Roda 'asmdbg license ARGS --json' e devolve {"ok", "error", "status"}.</summary>
    public delegate Task<JsonObject?> RunFn(params string[] args);

    private readonly RunFn _run;
    private readonly bool _closesProgram;
    private readonly DocView _text = new();
    private readonly TextBox _key = new() { MaxLength = 100, AccessibleName = "Chave da licença" };
    private readonly Field _field;
    private readonly Label _label = new() { Text = "Chave da licença:", AutoSize = true, ForeColor = Theme.Mut };
    private readonly NeonButton _activate = new("", "Ativar"), _file = new("", "Usar arquivo de licença…"),
        _buy = new("", "Comprar na Microsoft Store"), _check = new("↻", "Verificar agora"), _deactivate = new("", "Desativar neste computador"), _close = new("", "Fechar");
    private bool _working, _wentToStore;

    /// <param name="closesProgram">sem licenca ao abrir: fechar esta janela fecha o asmdbg</param>
    public LicenseDialog(JsonObject status, RunFn run, bool closesProgram = false)
    {
        _closesProgram = closesProgram;
        _run = run;
        Status = status;
        Text = "Licença do asmdbg";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        KeyPreview = true;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(620), Theme.S(330));
        _field = new Field(_key, Theme.S(460));
        _activate.Click += async (_, _) => await Do("activate", _key.Text.Trim());
        _check.Click += async (_, _) => await Do("refresh");
        _deactivate.Click += async (_, _) => { if (ConfirmDeactivate()) await Do("deactivate"); };
        _file.Click += async (_, _) => { if (PickFile() is { } path) await Do("import", path); };
        _close.Click += (_, _) => Close();
        _buy.Click += (_, _) => GoToStore();
        // de volta da Store: a compra ja vale
        Activated += async (_, _) => { if (_wentToStore) { _wentToStore = false; await Do("refresh"); } };
        _key.TextChanged += (_, _) => UpdateButtons();
        _key.KeyDown += async (_, e) =>
        {
            if (e.KeyCode != Keys.Enter) return;
            e.SuppressKeyPress = true;
            if (_activate.Enabled) await Do("activate", _key.Text.Trim());
        };
        Controls.AddRange([_text, _label, _field, _activate, _file, _check, _deactivate, _buy, _close]);
        HandleCreated += (_, _) => Theme.TitleBar(this);
        KeyDown += (_, e) => { if (e.KeyCode == Keys.Escape) Close(); };
        ShowStatus(null);
    }

    /// <summary>O ultimo estado (license_status).</summary>
    public JsonObject Status { get; private set; }
    public string PlainText => _text.PlainText;

    // ganchos dos testes
    internal Func<bool> ConfirmDeactivate = () => MessageBox.Show(
        "Desativar a licença neste computador?\n\nA vaga fica livre para ativar a mesma chave em outro. Aqui, dá para ativar de novo quando quiser.",
        "Licença", MessageBoxButtons.YesNo, MessageBoxIcon.Question) == DialogResult.Yes;
    internal Func<string?> PickFile = () =>
    {
        using var dlg = new OpenFileDialog { Title = "Arquivo de licença", Filter = "Licença do asmdbg (*.license)|*.license|Todos os arquivos|*.*" };
        return dlg.ShowDialog() == DialogResult.OK ? dlg.FileName : null;
    };
    internal Action<string> OpenStore = id => System.Diagnostics.Process.Start(
        new System.Diagnostics.ProcessStartInfo("ms-windows-store://pdp/?ProductId=" + id) { UseShellExecute = true })?.Dispose();
    internal NeonButton BuyButton => _buy;
    internal NeonButton CloseButton => _close;
    internal NeonButton ActivateButton => _activate;
    internal NeonButton CheckButton => _check;
    internal NeonButton DeactivateButton => _deactivate;
    internal TextBox KeyBox => _key;

    internal void GoToStore()
    {
        _wentToStore = true;
        OpenStore(StoreId(Status));
    }

    internal static string TitleOf(JsonObject? status) => (status?["state"]?.GetValue<string>(), StoreId(status).Length > 0) switch
    {
        ("not_checked", true) => "Licença não informada",
        ("refused", true) => "Licença não encontrada",
        var (state, _) => TitleOf(state ?? ""),
    };

    private static string TitleOf(string state) => state switch
    {
        "active" => "Licença ativa",
        "trial" => "Em avaliação",
        "not_checked" => "Ainda sem conexão",
        "trial_ended" => "Avaliação encerrada",
        "check_needed" => "Falta confirmar este computador",
        "first_check_needed" => "Falta a primeira conexão",
        "other_major" => "Licença de uma versão anterior",
        "refused" => "Chave recusada",
        _ => "Licença",
    };

    /// <summary>Uma linha para a tela Sobre e para o aviso ao abrir (null: nada a dizer).</summary>
    internal static string? Summary(JsonObject? status)
    {
        if (!Required(status)) return null;
        return TitleOf(status) + (Allowed(status) ? "" : CanEdit(status) ? ": só abrir e editar" : ": bloqueado");
    }

    internal static bool Required(JsonObject? status) => status?["required"]?.GetValue<bool>() == true;
    internal static bool Allowed(JsonObject? status) => status?["allowed"]?.GetValue<bool>() != false;

    /// <summary>Quem comprou e so precisa confirmar o computador ainda abre e edita; os outros bloqueados, nada.</summary>
    internal static bool CanEdit(JsonObject? status) => status?["editing"]?.GetValue<bool>() ?? Allowed(status);

    /// <summary>O produto na Microsoft Store; vazio na copia do site.</summary>
    internal static string StoreId(JsonObject? status) => status?["store_id"]?.GetValue<string>() ?? "";

    internal async Task Do(params string[] args)
    {
        if (_working) return;
        _working = true;
        ShowStatus(null);
        JsonObject? answer = null;
        string? error = null;
        try { answer = await _run(args); }
        catch (Exception ex) when (ex is InvalidOperationException or IOException or System.ComponentModel.Win32Exception or System.Text.Json.JsonException)
        {
            error = ex.Message;
        }
        _working = false;
        if (IsDisposed) return;
        if (answer?["status"] is JsonObject status) Status = status;
        bool ok = answer?["ok"]?.GetValue<bool>() == true;
        if (ok) _key.Clear();
        ShowStatus(ok ? null : error ?? answer?["error"]?.GetValue<string>() ?? "o asmdbg não respondeu");
    }

    private void ShowStatus(string? error)
    {
        string state = Status["state"]?.GetValue<string>() ?? "";
        var color = !Allowed(Status) ? Theme.Err : state is "not_checked" ? Theme.Warn : Theme.Ok;
        var blocks = new List<DocBlock>
        {
            new(TitleOf(Status), Theme.Big, color),
            new(Status["message"]?.GetValue<string>() ?? "", Theme.Ui, Theme.Ink, SpaceBefore: 6),
        };
        string key = Status["key"]?.GetValue<string>() ?? "";
        bool waiting = Status["waiting"]?.GetValue<bool>() == true;
        if (key.Length > 0) blocks.Add(new DocBlock($"Chave: {key}" + (waiting ? " (será ativada quando houver conexão)" : ""), Theme.Ui, Theme.Mut, SpaceBefore: 6));
        error ??= Status["problem"]?.GetValue<string>() is { Length: > 0 } last && !_working ? "Última tentativa: " + last : null;
        if (_working) blocks.Add(new DocBlock(StoreId(Status).Length > 0 ? "Consultando a Microsoft Store…" : "Falando com o servidor de licenças…", Theme.Ui, Theme.Acc2, SpaceBefore: 10));
        else if (error != null) blocks.Add(new DocBlock(error, Theme.Ui, Theme.Warn, SpaceBefore: 10));
        _text.SetBlocks(blocks);
        // so uma licenca que ocupa vaga no servidor pode ser desativada
        bool store = StoreId(Status).Length > 0;
        _deactivate.Visible = !store && state is ("active" or "check_needed") && Status["until"]?.GetValue<long>() != 0;
        _check.Visible = state != "active" || Status["until"]?.GetValue<long>() != 0;
        _label.Visible = _field.Visible = _activate.Visible = _file.Visible = !store;
        _buy.Visible = store && state is ("trial" or "trial_ended" or "refused");
        _close.SetLabel("", _closesProgram && !CanEdit(Status) ? "Sair do asmdbg" : "Fechar");
        PerformLayout();
        UpdateButtons();
    }

    private void UpdateButtons()
    {
        _activate.Enabled = !_working && _key.Text.Trim().Length > 0;
        _buy.Enabled = _check.Enabled = _deactivate.Enabled = _file.Enabled = !_working;
    }

    protected override void OnShown(EventArgs e)
    {
        base.OnShown(e);
        if (_key.CanFocus) _key.Focus();
        else if (_buy.Visible) _buy.Focus();
    }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_field == null) return;     // chamado pelo construtor base
        int x = Theme.S(20), w = ClientSize.Width - 2 * x, gap = Theme.S(8), h = ClientSize.Height;
        int bottom = h - Theme.S(16) - _close.Height, fieldTop = bottom - Theme.S(20) - _field.Height;
        _close.Location = new Point(x + w - _close.Width, bottom);
        _check.Location = new Point(x, bottom);
        _deactivate.Location = _buy.Location = new Point(_check.Right + gap, bottom);
        _activate.Location = new Point(x + w - _activate.Width, fieldTop);
        _field.SetBounds(x, fieldTop, w - _activate.Width - gap, _field.Height);
        _file.Location = new Point(x + w - _file.Width, fieldTop - gap - _file.Height);
        _label.Location = new Point(x, _file.Top + (_file.Height - _label.Height) / 2);
        _text.SetBounds(Theme.S(8), Theme.S(8), ClientSize.Width - Theme.S(16), _file.Top - Theme.S(12));
    }
}
