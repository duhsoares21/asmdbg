using System.Text.Json.Nodes;
using AsmdbgUI;
using TimeFlow;

namespace AsmdbgUI.Tests;

/// <summary>FX3b: o TimeFlow com gravacoes x86-64 — a janela capturada por frame (com a defasagem), o painel de
/// dados de um programa de console, a gravacao ao vivo (marcar, pausar e revisar, continuar, parar, salvar) e as
/// opcoes do Gravar no asmdbg. As gravacoes vem de tests/test_timeflow_ui.py: ASMDBG_TFLOW64_TEST (janela),
/// ASMDBG_TFLOW64_CONSOLE (console), ASMDBG_TFLOW64_EXPECT (o que o nucleo respondeu) e ASMDBG_TFLOW64_PROGRAM
/// (o exemplo com janela compilado para o TimeFlow, para gravar ao vivo).</summary>
internal static partial class Program
{
    private static JsonObject? X64Expect()
    {
        string? expect = Environment.GetEnvironmentVariable("ASMDBG_TFLOW64_EXPECT");
        return expect != null && File.Exists(expect) ? (JsonObject)JsonNode.Parse(File.ReadAllText(expect))! : null;
    }

    private static TimeFlowForm ShowForm(TimeFlowForm form)
    {
        form.StartPosition = FormStartPosition.Manual;
        form.Location = new Point(-3000, 0);
        form.Show();
        Application.DoEvents();
        return form;
    }

    private static void TestTimeFlowX64Options()
    {
        Eq("≈ 2,98 MB/s → o anel de 256 MB guarda os últimos ~86 s (estimado de um jogo SDL a 144 fps; a primeira gravação deste projeto mede o dele)",
            TimeFlowOptionsDialog.Estimate(256, 30), "estimativa 256 MB a 30/s");
        Eq("≈ 4,06 MB/s → o anel de 1 GB guarda os últimos ~4,2 min (estimado de um jogo SDL a 144 fps; a primeira gravação deste projeto mede o dele)",
            TimeFlowOptionsDialog.Estimate(1024, 60), "estimativa 1 GB a 60/s");
        Eq("≈ 1,90 MB/s → o anel de 128 MB guarda os últimos ~67 s (estimado de um jogo SDL a 144 fps; a primeira gravação deste projeto mede o dele)",
            TimeFlowOptionsDialog.Estimate(128, 0), "estimativa sem tela");
        // FX4b1: as taxas medidas na ultima gravacao do projeto (flow_x64_rates)
        var measured = TimeFlowRates.FromJson((JsonObject)JsonNode.Parse(
            "{\"ring\": {\"mb_s\": 1.0, \"measured\": true, \"seconds\": 12.5}, \"screen_30\": {\"mb_s\": 1.5, \"measured\": true, \"seconds\": 12.5}, "
            + "\"screen_60\": {\"mb_s\": 3.0, \"measured\": false, \"seconds\": 0}}")!);
        Eq("≈ 2,50 MB/s → o anel de 100 MB guarda os últimos ~40 s (medido na última gravação deste projeto)",
            TimeFlowOptionsDialog.Estimate(100, 30, measured), "estimativa medida");
        Eq("≈ 4,00 MB/s → o anel de 100 MB guarda os últimos ~25 s (blocos e escritas medidos na última gravação deste projeto; tela estimada de um jogo SDL)",
            TimeFlowOptionsDialog.Estimate(100, 60, measured), "estimativa com a tela sem medida");
        var suggested = (@"C:\p\src\frames.asm", 23, "run_frames.frame", (string?)null);
        using var dlg = new TimeFlowOptionsDialog(new TimeFlowRecordOptions(), suggested, (@"C:\p\src\outro.asm", 7));
        Eq("frames.asm:23 .frame  (sugerido)", dlg.FrameText, "marcador sugerido por padrao");
        dlg.ChooseRing(512);
        dlg.ChooseScreen(60);
        if (!dlg.EstimateText.StartsWith("≈ 4,06 MB/s → o anel de 512 MB", StringComparison.Ordinal)) throw new Exception(dlg.EstimateText);
        dlg.ChooseNone();
        Eq("nenhum (só tempo)", dlg.FrameText, "nenhum");
        if (!dlg.EstimateText.StartsWith("≈ 1,90 MB/s", StringComparison.Ordinal)) throw new Exception("sem marcador = sem tela: " + dlg.EstimateText);
        dlg.ChooseCursor();
        Eq("outro.asm:7", dlg.FrameText, "linha do cursor");
        var o = dlg.Options;
        Eq(@"C:\p\src\outro.asm 7 60 512", $"{o.FrameFile} {o.FrameLine} {o.Screen} {o.RingMb}", "opcoes escolhidas");
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg-tfopt-{Environment.ProcessId}");
        Theme.SetTimeFlowOptions(root, o);
        Eq("7 60", $"{Theme.TimeFlowOptions(root + Path.DirectorySeparatorChar)?.FrameLine} {Theme.TimeFlowOptions(root.ToUpperInvariant())?.Screen}", "lembradas por projeto");
        TestFrameSelector();
        var live = LiveStart.Parse(["--live", @"C:\p\x.exe", "--ring", "512", "--screen", "60", "--", "a b", "c"]);
        Eq(@"C:\p\x.exe 512 60 a b|c", $"{live?.Program} {live?.RingMb} {live?.Screen} {string.Join("|", live?.Args ?? [])}", "argumentos --live");
        if (LiveStart.Parse([@"C:\x.tflow"]) != null) throw new Exception("arquivo nao e --live");
    }

    /// <summary>FX4e: o seletor do marcador no ▾ do Gravar — os lacos da analise (o sugerido primeiro), arquivo e linha a mao
    /// (conferidos), a linha do cursor e nenhum; a escolha fica nas opcoes do projeto.</summary>
    private static void TestFrameSelector()
    {
        string dir = Path.Combine(Path.GetTempPath(), $"asmdbg-tfsel-{Environment.ProcessId}");
        Directory.CreateDirectory(Path.Combine(dir, "src"));
        try
        {
            string window = Path.Combine(dir, "src", "window.asm"), game = Path.Combine(dir, "src", "game.c");
            File.WriteAllLines(window, Enumerable.Range(1, 40).Select(i => $"; linha {i}"));
            File.WriteAllLines(game, Enumerable.Range(1, 12).Select(i => $"// linha {i}"));
            File.WriteAllText(Path.Combine(dir, "notas.txt"), "");
            var loops = new List<FrameLoop>
            {
                new(window, 30, "main.main_loop", "SDL_RenderPresent_sysv"),
                new(window, 12, "main.wait", null),
            };
            using var dlg = new TimeFlowOptionsDialog(new TimeFlowRecordOptions(), loops, (game, 5), null,
                [window, game, Path.Combine(dir, "notas.txt"), window]);
            Eq("window.asm:30 .main_loop  (sugerido)", dlg.FrameText, "seletor: sugerido por padrao");
            Eq("sugerido", dlg.ActiveSource, "seletor: botao sugerido");
            Eq("window.asm:30 .main_loop · chama SDL_RenderPresent_sysv|window.asm:12 .wait · só chama outras funções",
                string.Join("|", dlg.LoopTexts), "seletor: itens dos lacos");
            Eq($"{game}|{window}", string.Join("|", dlg.Files), "seletor: arquivos do projeto (.asm/.c/.inc, sem repetir)");
            dlg.ChooseLoop(1);
            Eq("window.asm:12 .wait  (laço da análise)", dlg.FrameText, "seletor: outro laco");
            if (Environment.GetEnvironmentVariable("ASMDBG_TEST_SHOTS") is { Length: > 0 } shots)
            {
                // conferencia visual opcional: a janela das opcoes pintada num .png
                dlg.StartPosition = FormStartPosition.Manual;
                dlg.Location = new Point(-3000, 0);
                dlg.Show();
                Application.DoEvents();
                using var bmp = new Bitmap(dlg.Width, dlg.Height);
                dlg.DrawToBitmap(bmp, new Rectangle(Point.Empty, bmp.Size));
                bmp.Save(Path.Combine(shots, "gravar-opcoes.png"));
                dlg.Hide();
            }
            Eq("laço", dlg.ActiveSource, "seletor: botao lacos");
            if (!dlg.FrameNote.StartsWith("Laço com chamadas que não chama", StringComparison.Ordinal)) throw new Exception("nota do laco: " + dlg.FrameNote);
            Eq("game.c tem 12 linhas", dlg.ChooseFileLine(game, "13") ?? "", "seletor: linha alem do fim");
            Eq("linha inválida", dlg.ChooseFileLine(game, "x") ?? "", "seletor: linha invalida");
            Eq("escolha um arquivo do projeto", dlg.ChooseFileLine(Path.Combine(dir, "nao.asm"), "1") ?? "", "seletor: arquivo inexistente");
            Eq("window.asm:12 .wait  (laço da análise)", dlg.FrameText, "seletor: erro nao troca o marcador");
            Eq("", dlg.ChooseFileLine(game, " 9 ") ?? "", "seletor: arquivo e linha aceitos");
            Eq("game.c:9  (arquivo e linha)", dlg.FrameText, "seletor: manual");
            Eq("manual", dlg.ActiveSource, "seletor: botao manual");
            Eq("", dlg.ChooseFileLine(window, "30") ?? "", "seletor: manual igual ao sugerido");
            Eq("sugerido", dlg.ActiveSource, "seletor: manual na linha do sugerido = sugerido");
            dlg.ChooseCursor();
            Eq("game.c:5 cursor", $"{dlg.FrameText} {dlg.ActiveSource}", "seletor: linha do cursor");
            dlg.ChooseNone();
            Eq("nenhum", dlg.ActiveSource, "seletor: nenhum");
            dlg.ChooseLoop(1);
            var o = dlg.Options;
            Eq($"{window} 12 False", $"{o.FrameFile} {o.FrameLine} {o.NoFrame}", "seletor: opcoes com o laco escolhido");
            Eq($" --frame \"{window}:12\"", o.FrameArgument, "seletor: o Gravar compila com a linha escolhida");
            // reaberto com as opcoes salvas: o laco escolhido continua marcado como laco
            using var again = new TimeFlowOptionsDialog(o, loops, null);
            Eq("window.asm:12 .wait  (laço da análise) laço", $"{again.FrameText} {again.ActiveSource}", "seletor: reaberto");
            using var manual = new TimeFlowOptionsDialog(new TimeFlowRecordOptions { FrameFile = game, FrameLine = 3 }, loops, null);
            Eq("game.c:3  (arquivo e linha) manual", $"{manual.FrameText} {manual.ActiveSource}", "seletor: reaberto manual");
            using var empty = new TimeFlowOptionsDialog(new TimeFlowRecordOptions(), new List<FrameLoop>(), null);
            Eq("nenhum (só tempo) nenhum", $"{empty.FrameText} {empty.ActiveSource}", "seletor: sem lacos");
        }
        finally { Directory.Delete(dir, true); }
    }

    private static long DecodeFrame(Color c) => c.B == 128 ? c.R + 256 * c.G : -1;

    private static void TestTimeFlowX64Recording()
    {
        string? gui = Environment.GetEnvironmentVariable("ASMDBG_TFLOW64_TEST");
        string? console = Environment.GetEnvironmentVariable("ASMDBG_TFLOW64_CONSOLE");
        var expect = X64Expect();
        if (gui == null || console == null || expect == null) { Console.WriteLine("  (sem gravacao x86-64: ASMDBG_TFLOW64_TEST)"); return; }
        var form = ShowForm(new TimeFlowForm(null));
        try
        {
            Pump(form.OpenFile(gui));
            var rec = form.Recording!;
            if (!rec.IsX64 || rec.Captures != expect["captures"]!.GetValue<long>()) throw new Exception($"gravacao: {rec.Machine} {rec.Captures}");
            if (!form.CaptureScreen.Visible || form.DataPanel.Visible || form.ScreenView.Visible) throw new Exception("tela: deveria mostrar a captura");
            if (rec.FrameAddr != rec.RecordedFrame) throw new Exception("marcador: o gravado");
            foreach (var probe in expect["probes"]!.AsArray())
            {
                long tick = probe!["tick"]!.GetValue<long>(), frame = probe["frame"]!.GetValue<long>(), shown = probe["capture_frame"]!.GetValue<long>();
                Pump(form.MoveTo(tick));
                if (!form.PositionText.StartsWith($"FRAME {frame.ToString("N0", System.Globalization.CultureInfo.GetCultureInfo("pt-BR"))} ", StringComparison.Ordinal))
                    throw new Exception($"posicao no tick {tick}: {form.PositionText}");
                long lag = probe["lag"]!.GetValue<long>();
                Eq(lag > 0 ? $"(−{lag})" : "", form.CaptureScreen.Badge, $"defasagem no frame {frame}");
                long painted = DecodeFrame(form.CaptureScreen.CenterColor);
                if (painted != probe["painted"]!.GetValue<long>()) throw new Exception($"frame {frame}: a captura {shown} mostra {painted}");
            }
            if (form.StateView.Rows.All(r => r.Variable.Name != "frame")) throw new Exception("Estado sem a variavel frame (escrita pelo projeto)");
            Pump(form.OpenFile(console));
            if (!form.DataPanel.Visible || form.CaptureScreen.Visible) throw new Exception("console: deveria mostrar o painel de dados");
            Pump(form.MoveTo(expect["console_tick"]!.GetValue<long>()));
            var names = form.DataPanel.Rows.Select(r => r.Name).ToList();
            if (names.Count < 4 || !names.Any(n => n == "counter") || !form.DataPanel.Rows.Any(r => r.After) || !form.DataPanel.Rows.Any(r => !r.After))
                throw new Exception("painel de dados: " + string.Join(", ", names));
        }
        finally { form.Close(); }
    }

    private static void PumpUntil(Func<bool> done, string what, int seconds = 30, Func<string>? detail = null)
    {
        var end = DateTime.UtcNow.AddSeconds(seconds);
        while (!done())
        {
            Application.DoEvents();
            Thread.Sleep(5);
            if (DateTime.UtcNow > end) throw new Exception("tempo esgotado: " + what + (detail != null ? " " + detail() : ""));
        }
    }

    private static void TestTimeFlowX64Live()
    {
        string? program = Environment.GetEnvironmentVariable("ASMDBG_TFLOW64_PROGRAM");
        if (program == null || !File.Exists(program)) { Console.WriteLine("  (sem programa: ASMDBG_TFLOW64_PROGRAM)"); return; }
        // o harness roda dentro de um Application.Run (InMessageLoop): as continuacoes dos awaits voltam a esta thread,
        // como no TimeFlow.exe, e o relogio ao vivo religado depois de um await toca
        if (SynchronizationContext.Current is not WindowsFormsSynchronizationContext) throw new Exception("fora do laco de mensagens");
        var form = ShowForm(new TimeFlowForm(null, new LiveStart(program, ["60", "0"], 64, 30)));
        try
        {
            PumpUntil(() => form.IsLive && form.LiveView.Screen.ImageSize.Width > 0, "primeira captura ao vivo");
            if (!form.LiveView.StatusText.Contains("frames (passagens pelo marcador)")) throw new Exception("estado ao vivo: " + form.LiveView.StatusText);
            Pump(form.MarkLive());
            Eq("1", form.LiveView.Marks.Count.ToString(), "marca ao vivo");
            Pump(form.ToggleLivePause());
            if (form.IsLive || form.Recording is not { IsX64: true, IsLive: true } rec) throw new Exception("pausar e revisar");
            if (rec.Marks.Count != 1) throw new Exception("a marca ao vivo virou tick: " + rec.Marks.Count);
            long first = rec.NowTick;
            Pump(form.ToggleLivePause());
            if (!form.IsLive) throw new Exception("continuar gravando");
            if (SynchronizationContext.Current is not WindowsFormsSynchronizationContext) throw new Exception("o contexto do WinForms se perdeu na pausa");
            double before = form.LiveStatus?["seconds"]?.GetValue<double>() ?? 0;
            PumpUntil(() => (form.LiveStatus?["seconds"]?.GetValue<double>() ?? 0) > before + 0.5,
                "continuou", 20, () => $"(polling={form.LivePolling}, timer={form.LiveTimerOn}, visible={form.IsLive}, status={form.Status}, s={form.LiveStatus?["seconds"]})");
            Pump(form.StopLive());
            if (form.IsLive || !form.LiveEnded || form.Recording == null || form.Recording.NowTick <= first) throw new Exception("parar: revisao do que foi gravado");
            string saved = Path.Combine(Path.GetTempPath(), $"asmdbg-tflive-{Environment.ProcessId}.tflow");
            try
            {
                Pump(form.Recording.Save(saved));
                if (new FileInfo(saved).Length < 1000) throw new Exception("arquivo salvo vazio");
            }
            finally { File.Delete(saved); }
        }
        finally { form.Close(); }
    }
}
