using System.Text.Json;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>A atualizacao na janela principal (core/update): procura uma vez por dia, avisa, e so baixa e instala quando o usuario
/// pede. O nucleo decide quando ja passou um dia; aqui so se pergunta de hora em hora.</summary>
public sealed partial class MainForm
{
    private JsonObject? _update;        // null ate o nucleo dizer; channel = false no codigo-fonte e na Store
    private string _announcedUpdate = "";
    private bool _installUpdate;
    private readonly System.Windows.Forms.Timer _updateTimer = new() { Interval = 60 * 60 * 1000 };

    private async Task StartUpdates()
    {
        await Task.Delay(4000);         // depois da tela de abertura, que cobriria o aviso
        if (IsDisposed) return;
        await LookForUpdate();
        if (IsDisposed || !UpdateDialog.HasChannel(_update)) return;
        _updateTimer.Tick += async (_, _) => await LookForUpdate();
        _updateTimer.Start();
    }

    /// <summary>Sozinho, sem incomodar: uma falha (sem internet) fica so para quem abrir a janela.</summary>
    private async Task LookForUpdate()
    {
        try
        {
            string[] question = Theme.CheckUpdates ? ["check", "--daily"] : ["status"];
            if (_backend != null && (await _backend.Update(question))?["status"] is JsonObject status && !IsDisposed) ShowUpdate(status);
        }
        catch (Exception ex) when (ex is IOException or InvalidOperationException or System.ComponentModel.Win32Exception or JsonException)
        {
            if (!IsDisposed) Log("[atualização] " + ex.Message);
        }
    }

    private void ShowUpdate(JsonObject status)
    {
        _update = status;
        bool available = UpdateDialog.Available(status);
        _btnMenu.HasNews = available;
        _top.Refresh();
        string version = UpdateDialog.Version(status);
        if (!available || !Theme.CheckUpdates || version == _announcedUpdate) return;
        _announcedUpdate = version;     // uma vez por abertura; a marca no botao do menu fica
        Log($"[atualização] há uma versão nova do asmdbg: {version} (menu, Atualizar)");
        _toast.Show($"ASMDBG {version} DISPONÍVEL · VEJA NO MENU", 6000);
    }

    private static string UpdateMenuText(JsonObject? status) =>
        UpdateDialog.Available(status) ? $"Atualizar para a {UpdateDialog.Version(status)}…" : "Procurar atualização…";

    private void OpenUpdate()
    {
        if (_backend == null || _update == null) return;
        using var dlg = new UpdateDialog(_update, _backend.Update);
        dlg.ShowDialog(this);
        _announcedUpdate = UpdateDialog.Version(dlg.Status);    // acabou de ver
        ShowUpdate(dlg.Status);
        if (!dlg.InstallNow) return;
        _installUpdate = true;
        Close();                        // OnFormClosing pergunta o que falta salvar e chama o instalador
        _installUpdate = false;
    }

    /// <summary>Com o usuario ja decidido a fechar: abre o instalador, que espera esta janela sumir. Se nao der, o asmdbg continua aberto.</summary>
    private bool StartInstaller()
    {
        string? error;
        try
        {
            var answer = _backend == null ? null : Task.Run(() => _backend.Update(["install"])).GetAwaiter().GetResult();
            error = answer?["ok"]?.GetValue<bool>() == true ? null : answer?["error"]?.GetValue<string>() ?? "o asmdbg não respondeu";
        }
        catch (Exception ex) when (ex is IOException or InvalidOperationException or System.ComponentModel.Win32Exception or JsonException) { error = ex.Message; }
        if (error != null) MessageBox.Show(this, "A atualização não começou: " + error, "Atualização do asmdbg", MessageBoxButtons.OK, MessageBoxIcon.Warning);
        return error == null;
    }
}
