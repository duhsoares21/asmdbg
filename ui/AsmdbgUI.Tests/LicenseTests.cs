using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>A janela da licenca e o que a janela principal faz sem ela (o nucleo e testado em tests/test_core_license.py).</summary>
internal static partial class Program
{
    private static JsonObject LicenseState(string state, bool allowed, long until = 1, string message = "texto do núcleo", string problem = "", string key = "", string store = "") => new()
    {
        ["required"] = true, ["allowed"] = allowed, ["state"] = state, ["message"] = message, ["problem"] = problem,
        ["key"] = key, ["waiting"] = false, ["until"] = until, ["major"] = 0,
        ["editing"] = allowed || state == "check_needed", ["store_id"] = store,
    };

    private static JsonObject LicenseAnswer(bool ok, string error, JsonObject status) => new() { ["ok"] = ok, ["error"] = error, ["status"] = status };

    private static void Check(bool ok, string what) { if (!ok) throw new Exception(what); }

    private static void TestLicenseDialogActivates()
    {
        var asked = new List<string>();
        var next = LicenseAnswer(false, "chave não encontrada", LicenseState("trial", true));
        using var dlg = new LicenseDialog(LicenseState("trial", true), args => { asked.Add(string.Join(' ', args)); return Task.FromResult<JsonObject?>(next); });
        Check(!dlg.ActivateButton.Enabled, "ativar sem chave");
        dlg.KeyBox.Text = "  ABC-1 ";
        Check(dlg.ActivateButton.Enabled, "ativar com chave");
        WaitTask(dlg.Do("activate", dlg.KeyBox.Text.Trim()));
        Check(asked[^1] == "activate ABC-1", asked[^1]);
        Check(dlg.PlainText.Contains("chave não encontrada") && dlg.KeyBox.Text.Length > 0, "o erro aparece e a chave fica para corrigir");
        next = LicenseAnswer(true, "", LicenseState("active", true, key: "…BC-1"));
        WaitTask(dlg.Do("activate", "ABC-1"));
        Check(dlg.PlainText.Contains("Licença ativa") && dlg.PlainText.Contains("…BC-1") && !dlg.PlainText.Contains("não encontrada"), dlg.PlainText);
        Check(dlg.KeyBox.Text.Length == 0 && LicenseDialog.Allowed(dlg.Status), "estado novo");
    }

    private static void TestLicenseDialogButtonsFollowTheState()
    {
        // Visible de um filho so vale com a janela na tela: fora dela
        void With(JsonObject status, Action<LicenseDialog> check)
        {
            using var dlg = new LicenseDialog(status, _ => Task.FromResult<JsonObject?>(null)) { StartPosition = FormStartPosition.Manual, Location = new Point(-4000, 0) };
            dlg.Show();
            Application.DoEvents();
            check(dlg);
        }
        With(LicenseState("active", true), d => Check(d.DeactivateButton.Visible && d.CheckButton.Visible, "ativa"));
        With(LicenseState("active", true, until: 0), d => Check(!d.DeactivateButton.Visible && !d.CheckButton.Visible, "permanente"));
        With(LicenseState("trial", true), d => Check(!d.DeactivateButton.Visible && d.CheckButton.Visible, "avaliacao"));
        With(LicenseState("check_needed", false, problem: "sem conexão"), d =>
        {
            Check(d.DeactivateButton.Visible && d.PlainText.Contains("Falta confirmar este computador") && d.PlainText.Contains("Última tentativa: sem conexão"), d.PlainText);
            WaitTask(d.Do("refresh"));
            Check(d.PlainText.Contains("não respondeu") && !LicenseDialog.Allowed(d.Status), "sem resposta, o estado fica");
        });
    }

    private static void TestLicenseTextsNeverSayAPurchaseExpired()
    {
        foreach (var state in new[] { "active", "check_needed", "other_major" })
        {
            string title = LicenseDialog.TitleOf(LicenseState(state, true)).ToLowerInvariant();
            Check(!title.Contains("venc") && !title.Contains("expir") && title != "licença", title);
        }
        Check(LicenseDialog.Summary(new JsonObject { ["required"] = false, ["allowed"] = true }) == null, "build do codigo-fonte");
        Check(LicenseDialog.Summary(LicenseState("check_needed", false))!.Contains("só abrir e editar"), "resumo");
        Check(LicenseDialog.Summary(LicenseState("trial_ended", false))!.EndsWith(": bloqueado"), "resumo da avaliacao");
    }

    private static void TestMainFormFollowsTheLicenseState()
    {
        using var form = new MainForm([]);
        bool Blocks() => (bool)typeof(MainForm).GetProperty("LicenseBlocks", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!.GetValue(form)!;
        Check(!Blocks(), "antes de o nucleo dizer, nada e bloqueado");
        WaitTask(CallForm<Task>(form, "OnLicenseChanged", LicenseState("trial", true)));
        Check(!Blocks(), "avaliacao");
        WaitTask(CallForm<Task>(form, "OnLicenseChanged", LicenseState("trial_ended", false)));
        Check(Blocks(), "encerrada");
        var detail = (DocView)typeof(MainForm).GetField("_findingDetail", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!.GetValue(form)!;
        Check(detail.PlainText.Contains("Sem análise"), "lista vazia parece codigo limpo: " + detail.PlainText);
        WaitTask(CallForm<Task>(form, "OnLicenseChanged", LicenseState("active", true)));
        Check(!Blocks() && !detail.PlainText.Contains("Sem análise"), "ativada");
    }

    private static void TestLicenseDialogOfTheStoreSellsInsteadOfAskingForAKey()
    {
        var asked = new List<string>();
        string? opened = null;
        var next = LicenseAnswer(true, "", LicenseState("active", true, until: 0, store: "9ABC"));
        using var dlg = new LicenseDialog(LicenseState("trial_ended", false, store: "9ABC"), args => { asked.Add(string.Join(' ', args)); return Task.FromResult<JsonObject?>(next); }, closesProgram: true)
            { StartPosition = FormStartPosition.Manual, Location = new Point(-4000, 0), OpenStore = id => opened = id };
        dlg.Show();
        Application.DoEvents();
        Check(dlg.BuyButton.Visible && !dlg.KeyBox.Visible && !dlg.ActivateButton.Visible && !dlg.DeactivateButton.Visible, "botoes da Store");
        Check(dlg.CloseButton.Text == "Sair do asmdbg", dlg.CloseButton.Text);
        dlg.GoToStore();
        Check(opened == "9ABC", "abre a pagina do produto");
        WaitTask(dlg.Do("refresh"));
        Check(asked.Contains("refresh") && dlg.PlainText.Contains("Licença ativa") && !dlg.BuyButton.Visible, dlg.PlainText);
        Check(dlg.CloseButton.Text == "Fechar", "comprou: continua no asmdbg");
        Check(LicenseDialog.TitleOf(LicenseState("refused", false, store: "9ABC")) == "Licença não encontrada", "sem chave na Store");
    }
}
