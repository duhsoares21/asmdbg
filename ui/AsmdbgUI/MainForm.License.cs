using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>A licenca na janela principal (core/license): o aviso ao abrir, o menu e a pergunta antes de compilar,
/// executar, analisar ou gravar. Quem bloqueia de verdade e o nucleo; aqui a janela so explica antes.</summary>
public sealed partial class MainForm
{
    private JsonObject? _license;       // null ate o nucleo dizer; required = false no build do codigo-fonte

    /// <summary>Sem licenca, so abrir e editar.</summary>
    private bool LicenseBlocks => !LicenseDialog.Allowed(_license);

    /// <summary>Evento do servidor: o primeiro depois de abrir, e cada mudanca de estado.</summary>
    private async Task OnLicenseChanged(JsonObject status)
    {
        bool wasBlocked = LicenseBlocks, isFirst = _license == null;
        _license = status;
        if (LicenseBlocks && !wasBlocked)
        {
            ApplyCheckResult(null);
            Log("[licença] " + status["message"]?.GetValue<string>());
            _toast.Show("SÓ ABRIR E EDITAR · VEJA LICENÇA NO MENU", 4000);
        }
        else if (isFirst && status["state"]?.GetValue<string>() != "active") Log("[licença] " + status["message"]?.GetValue<string>());
        if (wasBlocked && !LicenseBlocks) ApplyCheckResult(null);
        // so a analise recomeca sozinha; o resto o usuario pede
        if (wasBlocked && !LicenseBlocks && _root != null && !_busy && _run != RunState.Running) await RunCheck();
    }

    /// <summary>true se a licenca permite; se nao, mostra a janela da licenca (e vale o que o usuario fizer nela).</summary>
    private async Task<bool> RequireLicense()
    {
        if (_backend == null) return false;
        if (await _backend.Call("license_status") is JsonObject status) await OnLicenseChanged(status);
        if (LicenseBlocks) await ShowLicense();
        if (LicenseBlocks) SetState("bloqueado: " + LicenseDialog.TitleOf(_license?["state"]?.GetValue<string>() ?? "").ToLowerInvariant());
        return !LicenseBlocks;
    }

    private async Task ShowLicense()
    {
        if (_backend == null || _license == null) return;
        using var dlg = new LicenseDialog(_license, _backend.License);
        dlg.ShowDialog(this);
        await OnLicenseChanged(dlg.Status);
    }
}
