using System.Diagnostics;
using System.IO.Compression;
using System.Text.Json.Nodes;
using AsmdbgSetup;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>CM7c: a janela da atualizacao, o aviso na janela principal e o instalador trocando a versao (o nucleo e testado em
/// tests/test_core_update.py). Nada aqui instala de verdade: isso mexe no registro e no atalho do usuario.</summary>
internal static partial class Program
{
    private static JsonObject UpdateState(string version = "", bool downloaded = false, long check = 1, string notes = "") => new()
    {
        ["channel"] = true, ["current"] = "1.0.0", ["available"] = version.Length > 0, ["version"] = version, ["notes"] = notes,
        ["size"] = version.Length > 0 ? 110L << 20 : 0L, ["downloaded"] = downloaded, ["checked"] = check, ["problem"] = "",
    };

    private static void OffScreen(Form form)
    {
        form.StartPosition = FormStartPosition.Manual;
        form.Location = new Point(-4000, 0);
        form.Show();
        Application.DoEvents();
    }

    private static void TestUpdateDialogDownloadsOnlyWhenAsked()
    {
        var asked = new List<string>();
        var next = LicenseAnswer(true, "", UpdateState("1.0.1", notes: "Correção A.\nCorreção B."));
        using var dlg = new UpdateDialog(UpdateState(check: 0), (args, line, _) =>
        {
            asked.Add(string.Join(' ', args));
            line?.Invoke("baixando: 50% (55 de 110 MB)");
            return Task.FromResult<JsonObject?>(next.DeepClone().AsObject());
        });
        OffScreen(dlg);     // sem aviso ainda: procura ao abrir
        Check(string.Join('|', asked) == "check", string.Join('|', asked));
        Check(dlg.UpdateButton.Visible && dlg.PlainText.Contains("asmdbg 1.0.1") && dlg.PlainText.Contains("110 MB") && dlg.PlainText.Contains("Correção B."), dlg.PlainText);
        Check(!dlg.InstallNow, "nada sem clique");
        next = LicenseAnswer(false, "o arquivo baixado não é o instalador", UpdateState("1.0.1"));
        WaitTask(CallPrivate<Task>(dlg, "Download"));
        Check(dlg.Visible && !dlg.InstallNow && dlg.PlainText.Contains("não é o instalador") && dlg.UpdateButton.Enabled, "falhou: fica aberta para tentar de novo: " + dlg.PlainText);
        next = LicenseAnswer(true, "", UpdateState("1.0.1", downloaded: true));
        WaitTask(CallPrivate<Task>(dlg, "Download"));
        Check(dlg.InstallNow && !dlg.Visible, "baixou: fecha para instalar");
        Check(string.Join('|', asked) == "check|download|download", string.Join('|', asked));
    }

    private static T CallPrivate<T>(object target, string method, params object?[] args) =>
        (T)target.GetType().GetMethod(method, System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!.Invoke(target, args)!;

    private static void TestUpdateDialogClosedStopsTheDownload()
    {
        var pending = new TaskCompletionSource<JsonObject?>();
        using var dlg = new UpdateDialog(UpdateState("1.0.1"), (_, _, cancel) => { cancel.Register(() => pending.TrySetCanceled(cancel)); return pending.Task; });
        OffScreen(dlg);
        var download = CallPrivate<Task>(dlg, "Download");
        Check(!dlg.UpdateButton.Enabled && !dlg.CheckButton.Enabled && dlg.PlainText.Contains("Baixando"), "baixando");
        dlg.Close();
        WaitTask(download);
        Check(pending.Task.IsCanceled && !dlg.InstallNow, "fechar cancela e nao instala");
    }

    private static void TestUpdateDialogSaysWhenUpToDate()
    {
        using var dlg = new UpdateDialog(UpdateState(), (_, _, _) => Task.FromResult<JsonObject?>(LicenseAnswer(false, "sem conexão com o site", UpdateState())));
        OffScreen(dlg);
        Check(!dlg.UpdateButton.Visible && dlg.PlainText.Contains("está em dia") && dlg.PlainText.Contains("sem conexão"), dlg.PlainText);
    }

    private static void TestMainFormMarksTheMenuWhenThereIsAnUpdate()
    {
        using var form = new MainForm([]);
        var menu = Private<BarButton>(form, "_btnMenu");
        string Text() => (string)typeof(MainForm).GetMethod("UpdateMenuText", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static)!
            .Invoke(null, [Private<JsonObject>(form, "_update")])!;
        CallForm<object?>(form, "ShowUpdate", UpdateState());
        Check(!menu.HasNews && Text() == "Procurar atualização…", Text());
        CallForm<object?>(form, "ShowUpdate", UpdateState("1.0.1"));
        Check(menu.HasNews && Text() == "Atualizar para a 1.0.1…", Text());
        Check(Private<TextBox>(form, "_output").Text.Split("1.0.1").Length == 2, "avisa");
        CallForm<object?>(form, "ShowUpdate", UpdateState("1.0.1"));
        Check(Private<TextBox>(form, "_output").Text.Split("1.0.1").Length == 2, "uma vez so por versao");
        CallForm<object?>(form, "ShowUpdate", UpdateState());
        Check(!menu.HasNews, "ja atualizado");
    }

    private static void TestSettingsTurnTheDailyUpdateCheckOff()
    {
        bool before = Theme.CheckUpdates;
        try
        {
            Check(before, "ligada por padrao");
            using var dlg = new SettingsDialog(hasUpdates: true);
            OffScreen(dlg);
            Check(dlg.UpdatesButton.Visible && dlg.UpdatesButton.Active, "botao ligado");
            typeof(Control).GetMethod("OnClick", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!.Invoke(dlg.UpdatesButton, [EventArgs.Empty]);
            Check(!Theme.CheckUpdates && !dlg.UpdatesButton.Active, "desligou");
            Check(JsonNode.Parse(File.ReadAllText(SettingsFile))!["CheckUpdates"]!.GetValue<bool>() == false, "gravado");
            using var other = new SettingsDialog();
            OffScreen(other);
            Check(other.UpdatesButton.Parent == null, "a copia que nao se atualiza nao mostra");
        }
        finally { Theme.CheckUpdates = before; }
    }

    // ───────────── o instalador ─────────────
    private static MemoryStream Package(params (string Name, string Text)[] files)
    {
        var stream = new MemoryStream();
        using (var zip = new ZipArchive(stream, ZipArchiveMode.Create, leaveOpen: true))
            foreach (var (name, text) in files)
                using (var writer = new StreamWriter(zip.CreateEntry(name).Open())) writer.Write(text);
        stream.Position = 0;
        return stream;
    }

    private static void InInstall(Action<string, string> body)
    {
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg-setup-test-{Environment.ProcessId}"), dir = Path.Combine(root, "asmdbg");
        Directory.CreateDirectory(root);
        try { body(root, dir); }
        finally { Directory.Delete(root, true); }
    }

    private static string Files(string dir) => string.Join('|', Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories)
        .Select(f => Path.GetRelativePath(dir, f) + "=" + File.ReadAllText(f)).Order(StringComparer.Ordinal));

    private static void TestSetupReplacesTheWholeFolder() => InInstall((root, dir) =>
    {
        Installer.PlaceFiles(Package(("AsmdbgUI.exe", "1"), ("old/x.dll", "1")), dir);
        Eq(@"AsmdbgUI.exe=1|old\x.dll=1", Files(dir), "primeira");
        File.SetAttributes(Path.Combine(dir, "old", "x.dll"), FileAttributes.ReadOnly);
        Directory.CreateDirectory(dir + ".asmdbg-new");     // sobra de uma instalacao interrompida
        File.WriteAllText(Path.Combine(dir + ".asmdbg-new", "lixo"), "");
        Installer.PlaceFiles(Package(("AsmdbgUI.exe", "2"), ("y.dll", "2")), dir);
        Eq("AsmdbgUI.exe=2|y.dll=2", Files(dir), "trocada");
        Eq("asmdbg", string.Join('|', Directory.GetFileSystemEntries(root).Select(Path.GetFileName)), "sem sobras");
        string other = Path.Combine(root, "documentos");
        Directory.CreateDirectory(other);
        File.WriteAllText(Path.Combine(other, "a.txt"), "meu");
        try { Installer.PlaceFiles(Package(("AsmdbgUI.exe", "2")), other); throw new Exception("aceitou outra pasta"); }
        catch (InvalidOperationException) { }
        Eq("a.txt=meu", Files(other), "pasta alheia intacta");
    });

    private static void TestSetupThatFailsKeepsTheInstalledVersion() => InInstall((root, dir) =>
    {
        Installer.PlaceFiles(Package(("AsmdbgUI.exe", "1"), ("a.dll", "1")), dir);
        void Fails<T>(Stream package, string what) where T : Exception
        {
            try { Installer.PlaceFiles(package, dir); }
            catch (T)
            {
                Eq("AsmdbgUI.exe=1|a.dll=1", Files(dir), what);
                Eq("asmdbg", string.Join('|', Directory.GetFileSystemEntries(root).Select(Path.GetFileName)), what + ": sobras");
                return;
            }
            throw new Exception(what + ": devia falhar");
        }
        Fails<InvalidDataException>(new MemoryStream(new byte[100]), "pacote quebrado");
        Fails<InvalidDataException>(Package(("AsmdbgUI.exe", "2"), ("../fora.dll", "2")), "caminho fora da pasta");
        using (File.Open(Path.Combine(dir, "a.dll"), FileMode.Open, FileAccess.Read, FileShare.Read))
            Fails<IOException>(Package(("AsmdbgUI.exe", "2"), ("a.dll", "2")), "arquivo em uso");
    });

    private static Process RunFrom(string dir)
    {
        string exe = Path.Combine(dir, "TimeFlow.exe");
        File.Copy(Path.Combine(Environment.SystemDirectory, "ping.exe"), exe);
        return Process.Start(new ProcessStartInfo(exe, "-n 60 127.0.0.1") { CreateNoWindow = true, UseShellExecute = false })!;
    }

    private static void TestSetupNamesTheProgramThatIsOpen() => InInstall((_, dir) =>
    {
        Installer.PlaceFiles(Package(("AsmdbgUI.exe", "1")), dir);
        using var running = RunFrom(dir);
        try
        {
            Eq("TimeFlow", string.Join('|', Installer.RunningFrom(dir)), "aberto");
            try { Installer.PlaceFiles(Package(("AsmdbgUI.exe", "2")), dir); throw new Exception("trocou com programa aberto"); }
            catch (ProgramOpenException ex) { Check(ex.Message.Contains("TimeFlow"), ex.Message); }
            Eq("1", File.ReadAllText(Path.Combine(dir, "AsmdbgUI.exe")), "intacta");
        }
        finally { running.Kill(); running.WaitForExit(); }
    });

    private static void WaitUntil(Func<bool> done, string what)
    {
        var limit = Stopwatch.StartNew();
        while (!done())
        {
            if (limit.ElapsedMilliseconds > 15000) throw new Exception("esperando: " + what);
            Application.DoEvents();
            Thread.Sleep(10);
        }
    }

    private static void TestSetupUpdateWaitsForAsmdbgAndOpensItAgain() => InInstall((_, dir) =>
    {
        Directory.CreateDirectory(dir);
        using (var source = typeof(SetupForm).Assembly.GetManifestResourceStream("LICENSE.md")!)
        using (var copy = File.Create(Path.Combine(dir, "LICENSE.md"))) source.CopyTo(copy);
        using var running = RunFrom(dir);
        var log = new List<string>();
        try
        {
            using var form = new SetupForm(dir, update: true, hasPayload: true)
            {
                InstallTo = (d, _, _) => log.Add("instalar " + d), OpenProgram = d => log.Add("abrir " + d), WaitForClose = TimeSpan.FromMilliseconds(700),
            };
            var status = form.Controls.OfType<Label>().Single(l => l.Location.Y > 240);
            var go = form.Controls.OfType<Button>().Single(b => b.Text == "Atualizar");
            OffScreen(form);        // mesma EULA: comeca sozinho
            WaitUntil(() => status.Text.StartsWith("falhou"), "desistir com o programa aberto");
            Check(log.Count == 0 && status.Text.Contains("TimeFlow") && go.Enabled, status.Text);
            running.Kill();
            running.WaitForExit();
            go.PerformClick();
            WaitUntil(() => log.Count == 2, "instalar");
            Eq($"instalar {dir}|abrir {dir}", string.Join('|', log), "ordem");
            WaitUntil(() => !form.Visible, "fechar o instalador");
        }
        finally { if (!running.HasExited) { running.Kill(); running.WaitForExit(); } }
    });

    private static void TestSetupUpdateAsksWhenTheEulaChanged() => InInstall((_, dir) =>
    {
        Directory.CreateDirectory(dir);
        File.WriteAllText(Path.Combine(dir, "LICENSE.md"), "# outra EULA");
        int installs = 0;
        using var form = new SetupForm(dir, update: true, hasPayload: true) { InstallTo = (_, _, _) => installs++, OpenProgram = _ => { } };
        OffScreen(form);
        var go = form.Controls.OfType<Button>().Single(b => b.Text == "Atualizar");
        Check(!go.Enabled && installs == 0 && form.Controls.OfType<Label>().Any(l => l.Text.Contains("EULA mudou")), "nao instala sem aceite");
        form.Controls.OfType<CheckBox>().Single(c => c.Text.StartsWith("Li e aceito")).Checked = true;
        Check(go.Enabled, "aceitou");
        go.PerformClick();
        WaitUntil(() => installs == 1, "instalar");
    });
}
