using System.Reflection;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>P2: assistente do novo projeto (opcoes, validacao, erro do servidor na propria janela).</summary>
internal static partial class Program
{
    private static void TestNewProjectDialogOptions()
    {
        string dir = Path.Combine(Path.GetTempPath(), $"asmdbg-new-{Environment.ProcessId}");
        NewProjectOptions? sent = null;
        string? serverError = "a pasta ja existe e nao esta vazia";
        using var dlg = new NewProjectDialog(o => { sent = o; return Task.FromResult(serverError); }, dir);
        var o = dlg.Current();
        if (o.Name != "meu_projeto" || o.Location != dir || string.Join(",", o.Platforms) != "windows,linux" || o.MainLang != "asm"
            || o.Wrapper || !o.Sample || o.Git || !o.Toml) throw new Exception("padrao: " + o);
        if (!dlg.PreviewText.Contains(Path.Combine(dir, "meu_projeto")) || !dlg.PreviewText.Contains("ABI da plataforma"))
            throw new Exception("previa: " + dlg.PreviewText);
        Click(dlg.GuiButton);
        if (dlg.Current().Kind != "gui" || !dlg.PreviewText.Contains("GUI SDL3")) throw new Exception("gui: " + dlg.PreviewText);
        Click(dlg.MainCButton);
        Click(dlg.WrapperButton);
        Click(dlg.SampleButton);
        o = dlg.Current();
        if (o.MainLang != "c" || !o.Wrapper || o.Sample) throw new Exception("toggles: " + o);
        if (!dlg.PreviewText.Contains("wrappers C no Windows")) throw new Exception("previa wrapper: " + dlg.PreviewText);
        if (dlg.WrapperButton.Text.Contains("Brick") || dlg.WrapperInfoButton.Icon != "ⓘ" || !dlg.WrapperInfoButton.Enabled
            || !NewProjectDialog.WrapperInfo.Contains("wrapper_sysv.c") || NewProjectDialog.WrapperInfo.Contains("Brick"))
            throw new Exception("info do wrapper: " + dlg.WrapperButton.Text);
        _ = dlg.Handle;                                 // BeginInvoke do filtro precisa da janela
        Click(dlg.WrapperInfoButton);
        if (!dlg.InfoOpen) throw new Exception("info devia abrir no clique");
        Click(dlg.WrapperInfoButton);
        if (dlg.InfoOpen) throw new Exception("segundo clique no ⓘ devia fechar");
        foreach (var (msg, hwnd, key, fecha) in new (int, IntPtr, int, bool)[] {
                     (0x201, dlg.WrapperInfoButton.Handle, 0, false),   // clique no proprio ⓘ: quem alterna e o Click
                     (0x201, dlg.NameBox.Handle, 0, true),              // clique fora
                     (0xA1, dlg.Handle, 0, true),                       // barra de titulo
                     (0x100, dlg.NameBox.Handle, (int)Keys.Escape, true) })
        {
            Click(dlg.WrapperInfoButton);
            var filter = (IMessageFilter)typeof(NewProjectDialog).GetField("_infoCloser", BindingFlags.NonPublic | BindingFlags.Instance)!.GetValue(dlg)!;
            var m = Message.Create(hwnd, msg, key, IntPtr.Zero);
            filter.PreFilterMessage(ref m);
            Application.DoEvents();
            if (dlg.InfoOpen == fecha) throw new Exception($"info msg 0x{msg:X}: aberta={dlg.InfoOpen}");
            dlg.HideInfo();
        }
        // platform.inc: opcional e informado; o exemplo traz junto (botao travado ligado)
        if (!dlg.PlatformIncButton.Enabled || dlg.Current().PlatformInc || !dlg.PreviewText.Contains("em branco (sem código)"))
            throw new Exception("em branco sem platform.inc: " + dlg.PreviewText);
        Click(dlg.PlatformIncButton);
        if (!dlg.Current().PlatformInc || !dlg.PlatformIncButton.Active || !dlg.PreviewText.Contains("em branco + platform.inc"))
            throw new Exception("platform.inc marcado: " + dlg.PreviewText);
        Click(dlg.PlatformIncButton);
        Click(dlg.SampleButton);
        if (dlg.PlatformIncButton.Enabled || !dlg.PlatformIncButton.Active || !dlg.Current().PlatformInc)
            throw new Exception("exemplo devia trazer o platform.inc");
        Click(dlg.SampleButton);
        if (dlg.Current().PlatformInc) throw new Exception("sem exemplo volta a escolha do usuario (desligado)");
        if (!NewProjectDialog.PlatformInfo.Contains("EXTCALL") || !NewProjectDialog.PlatformInfo.Contains("opcional"))
            throw new Exception("texto do platform.inc");
        Click(dlg.PlatformInfoButton);
        if (dlg.OpenInfoButton != dlg.PlatformInfoButton) throw new Exception("info do platform.inc devia abrir");
        Click(dlg.WrapperInfoButton);                   // trocar de ⓘ fecha um e abre o outro
        if (dlg.OpenInfoButton != dlg.WrapperInfoButton) throw new Exception("troca de info");
        dlg.HideInfo();
        dlg.PerformLayout();
        var row = dlg.SampleButton.Parent!;                // linha Opcoes inteira dentro da janela
        if (row.Right > dlg.ClientSize.Width - 10) throw new Exception($"linha Opcoes estoura: {row.Right} > {dlg.ClientSize.Width}");
        Click(dlg.WindowsButton);                       // sem Windows o wrapper nao vale
        if (dlg.WrapperButton.Enabled || dlg.Current().Wrapper) throw new Exception("wrapper sem Windows");
        Click(dlg.LinuxButton);                         // nenhuma plataforma
        if (dlg.CreateButton.Enabled || !dlg.ErrorText.Contains("Windows, Linux")) throw new Exception("sem plataforma: " + dlg.ErrorText);
        Click(dlg.WindowsButton);
        dlg.NameBox.Text = "1ruim";
        if (dlg.CreateButton.Enabled || !dlg.ErrorText.StartsWith("Nome")) throw new Exception("nome: " + dlg.ErrorText);
        dlg.NameBox.Text = "bom-nome";
        if (!dlg.CreateButton.Enabled) throw new Exception("valido devia habilitar Criar: " + dlg.ErrorText);
        dlg.Submit().GetAwaiter().GetResult();          // servidor recusa: erro fica na janela
        if (sent == null || sent.Name != "bom-nome" || !sent.Wrapper || sent.Kind != "gui" || dlg.Result != null || dlg.ErrorText != serverError)
            throw new Exception("erro do servidor: " + dlg.ErrorText);
        serverError = null;
        dlg.Submit().GetAwaiter().GetResult();
        if (dlg.Result?.Name != "bom-nome" || dlg.DialogResult != DialogResult.OK) throw new Exception("criar");
    }

    private static void TestNewProjectValidateExisting()
    {
        string dir = Path.Combine(Path.GetTempPath(), $"asmdbg-new2-{Environment.ProcessId}");
        Directory.CreateDirectory(Path.Combine(dir, "x"));
        try
        {
            File.WriteAllText(Path.Combine(dir, "x", "a.txt"), "");
            var o = new NewProjectOptions("x", dir, ["windows"], "asm", false, true, false, true);
            if (NewProjectDialog.Validate(o)?.Contains("não está vazia") != true) throw new Exception("pasta ocupada");
            if (NewProjectDialog.Validate(o with { Name = "y" }) != null) throw new Exception("pasta livre");
        }
        finally { Directory.Delete(dir, true); }
    }
}
