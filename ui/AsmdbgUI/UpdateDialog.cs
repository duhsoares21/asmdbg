using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>"Atualização" (menu ☰, so no programa do site): a versao nova, o que muda, baixar e instalar. Quem confere a assinatura e
/// o arquivo e o nucleo (core/update); a janela so mostra e pede.</summary>
public sealed class UpdateDialog : Form
{
    /// <summary>Roda 'asmdbg update ARGS --json' e devolve {"ok", "error", "status"}; `onLine` e o andamento.</summary>
    public delegate Task<JsonObject?> RunFn(string[] args, Action<string>? onLine, CancellationToken cancel);

    private readonly RunFn _run;
    private readonly DocView _text = new();
    private readonly NeonButton _check = new("↻", "Procurar agora"), _update = new("⬇", "Atualizar"), _close = new("", "Fechar");
    private readonly CancellationTokenSource _closed = new();
    private bool _working;

    public UpdateDialog(JsonObject status, RunFn run)
    {
        _run = run;
        Status = status;
        Text = "Atualização do asmdbg";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        KeyPreview = true;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(620), Theme.S(360));
        _check.Click += async (_, _) => await Do("check");
        _update.Click += async (_, _) => await Download();
        _close.Click += (_, _) => Close();
        Controls.AddRange([_text, _check, _update, _close]);
        HandleCreated += (_, _) => Theme.TitleBar(this);
        KeyDown += (_, e) => { if (e.KeyCode == Keys.Escape) Close(); };
        // quem abriu pelo menu sem aviso nenhum quer saber agora
        Shown += async (_, _) => { if (!Available(Status)) await Do("check"); };
        FormClosed += (_, _) => _closed.Cancel();       // no meio do download, para o download
        ShowStatus(null, null);
    }

    /// <summary>O ultimo estado (asmdbg update status).</summary>
    public JsonObject Status { get; private set; }

    /// <summary>O instalador esta baixado e conferido, e o usuario pediu para instalar: falta fechar o asmdbg.</summary>
    public bool InstallNow { get; private set; }

    public string PlainText => _text.PlainText;
    internal NeonButton UpdateButton => _update;
    internal NeonButton CheckButton => _check;

    /// <summary>Esta copia se atualiza pelo site.</summary>
    internal static bool HasChannel(JsonObject? status) => status?["channel"]?.GetValue<bool>() == true;
    internal static bool Available(JsonObject? status) => status?["available"]?.GetValue<bool>() == true;
    internal static string Version(JsonObject? status) => status?["version"]?.GetValue<string>() ?? "";

    private async Task Download()
    {
        if (!await Do("download")) return;
        InstallNow = true;
        Close();
    }

    /// <summary>true se deu certo e a janela continua aberta.</summary>
    internal async Task<bool> Do(string command)
    {
        if (_working) return false;
        _working = true;
        ShowStatus(command == "check" ? "Procurando a versão mais nova…" : "Baixando…", null);
        JsonObject? answer = null;
        string? error = null;
        try
        {
            answer = await _run([command], line => { if (IsHandleCreated) BeginInvoke(() => { if (_working) ShowStatus(line, null); }); }, _closed.Token);
        }
        catch (OperationCanceledException) { return false; }
        catch (Exception ex) when (ex is InvalidOperationException or IOException or System.ComponentModel.Win32Exception or System.Text.Json.JsonException)
        {
            error = ex.Message;
        }
        _working = false;
        if (IsDisposed || _closed.IsCancellationRequested) return false;
        if (answer?["status"] is JsonObject status) Status = status;
        bool ok = answer?["ok"]?.GetValue<bool>() == true;
        ShowStatus(null, ok ? null : error ?? answer?["error"]?.GetValue<string>() ?? "o asmdbg não respondeu");
        return ok;
    }

    private void ShowStatus(string? progress, string? error)
    {
        bool available = Available(Status), known = Status["checked"]?.GetValue<long>() > 0;
        string current = Status["current"]?.GetValue<string>() ?? "";
        var blocks = new List<DocBlock>
        {
            new(available ? "asmdbg " + Version(Status) : known ? "O asmdbg está em dia" : "Atualização", Theme.Big, available ? Theme.Acc2 : Theme.Ok),
            new(available ? $"Você usa a {current}. O download tem {ToolsPanel.Human(Status["size"]!.GetValue<long>())}." : $"Você usa a versão {current}.",
                Theme.Ui, Theme.Ink, SpaceBefore: 6),
        };
        if (available)
        {
            string notes = Status["notes"]?.GetValue<string>() ?? "";
            if (notes.Length > 0) blocks.Add(new DocBlock("O que muda", Theme.UiBold, Theme.Acc2, SpaceBefore: 12));
            foreach (var line in notes.ReplaceLineEndings("\n").Split('\n', StringSplitOptions.RemoveEmptyEntries)) blocks.Add(new DocBlock(line, Theme.Ui, Theme.Ink));
            blocks.Add(new DocBlock("Ao atualizar, o asmdbg fecha (perguntando antes sobre o que não foi salvo), instala e abre de novo. " +
                "Suas configurações, ferramentas e projetos ficam como estão.", Theme.UiSmall, Theme.Mut, SpaceBefore: 12));
        }
        if (progress != null) blocks.Add(new DocBlock(progress, Theme.Ui, Theme.Acc2, SpaceBefore: 10));
        else if (error != null) blocks.Add(new DocBlock(error, Theme.Ui, Theme.Warn, SpaceBefore: 10));
        _text.SetBlocks(blocks);
        _update.SetLabel("⬇", Status["downloaded"]?.GetValue<bool>() == true ? "Instalar" : "Baixar e instalar");
        _update.Visible = available;
        _update.Enabled = _check.Enabled = !_working;
        PerformLayout();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing) _closed.Dispose();
        base.Dispose(disposing);
    }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_close == null) return;     // chamado pelo construtor base
        int x = Theme.S(20), bottom = ClientSize.Height - Theme.S(16) - _close.Height;
        _close.Location = new Point(ClientSize.Width - x - _close.Width, bottom);
        _update.Location = new Point(_close.Left - Theme.S(8) - _update.Width, bottom);
        _check.Location = new Point(x, bottom);
        _text.SetBounds(Theme.S(8), Theme.S(8), ClientSize.Width - Theme.S(16), bottom - Theme.S(20));
    }
}
