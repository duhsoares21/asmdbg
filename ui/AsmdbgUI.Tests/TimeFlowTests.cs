using System.Text.Json.Nodes;
using AsmdbgUI;
using TimeFlow;

namespace AsmdbgUI.Tests;

/// <summary>FX1c: o TimeFlow percorre uma gravacao DOS por bloco, por frame e reproduzindo, sozinho (a janela
/// abre o .tflow com o nucleo) — e o asmdbg acha o TimeFlow.exe e guarda as gravacoes temporarias.
/// A gravacao vem de tests/test_timeflow_ui.py (ASMDBG_TFLOW_TEST = arquivo, ASMDBG_TFLOW_EXPECT = o que o
/// nucleo respondeu: trechos, frames, mudancas); sem ela os testes que precisam dela nao rodam.</summary>
internal static partial class Program
{
    private static void Pump(Task t)
    {
        var end = DateTime.UtcNow.AddSeconds(60);
        while (!t.IsCompleted)
        {
            Application.DoEvents();
            Thread.Sleep(2);
            if (DateTime.UtcNow > end) throw new Exception("tempo esgotado esperando o TimeFlow");
        }
        t.GetAwaiter().GetResult();
    }

    private static T Pump<T>(Task<T> t) { Pump((Task)t); return t.Result; }

    private static (string File, JsonObject Expect)? TimeFlowInput()
    {
        string? file = Environment.GetEnvironmentVariable("ASMDBG_TFLOW_TEST");
        string? expect = Environment.GetEnvironmentVariable("ASMDBG_TFLOW_EXPECT");
        if (file == null || expect == null || !File.Exists(file)) return null;
        return (file, (JsonObject)JsonNode.Parse(File.ReadAllText(expect))!);
    }

    private static List<long> Longs(JsonNode? n) => (n?.AsArray() ?? []).Select(x => x!.GetValue<long>()).ToList();

    private static void TestTimeFlowFindsTheExe()
    {
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg-tf-{Environment.ProcessId}");
        try
        {
            string bin = Path.Combine(root, "ui", "AsmdbgUI", "bin", "Release", "net10.0-windows");
            string release = Path.Combine(root, "ui", "TimeFlow", "bin", "Release", "net10.0-windows", "TimeFlow.exe");
            Directory.CreateDirectory(bin);
            Directory.CreateDirectory(Path.GetDirectoryName(release)!);
            File.WriteAllText(release, "");
            string? saved = Environment.GetEnvironmentVariable("ASMDBG_TIMEFLOW");
            Environment.SetEnvironmentVariable("ASMDBG_TIMEFLOW", null);
            try
            {
                Eq(release, MainForm.FindTimeFlow(bin) ?? "", "build do repositorio acima do exe");
                File.WriteAllText(Path.Combine(bin, "TimeFlow.exe"), "");
                Eq(Path.Combine(bin, "TimeFlow.exe"), MainForm.FindTimeFlow(bin) ?? "", "ao lado do AsmdbgUI.exe vence");
            }
            finally { Environment.SetEnvironmentVariable("ASMDBG_TIMEFLOW", saved); }
        }
        finally { Directory.Delete(root, true); }
    }

    private static void TestTimeFlowKeepsTheNewestRecordings()
    {
        string dir = Path.Combine(Path.GetTempPath(), $"asmdbg-tfrec-{Environment.ProcessId}");
        Directory.CreateDirectory(dir);
        try
        {
            var now = new DateTime(2026, 12, 22, 9, 5, 7);
            Eq(Path.Combine(dir, "jogo-20261222-090507.tflow"), MainForm.NewRecordingPath(dir, @"C:\p\build\jogo.com", now), "nome");
            for (int i = 0; i < 8; i++)
            {
                string f = Path.Combine(dir, $"g{i}.tflow");
                File.WriteAllText(f, "x");
                File.SetLastWriteTimeUtc(f, now.AddMinutes(i));
            }
            File.WriteAllText(Path.Combine(dir, "outro.txt"), "fica");
            MainForm.PruneRecordings(dir, 5);
            var left = Directory.GetFiles(dir, "*.tflow").Select(Path.GetFileName).OrderBy(x => x).ToArray();
            Eq("g3.tflow g4.tflow g5.tflow g6.tflow g7.tflow", string.Join(" ", left), "as 5 mais novas");
            if (!File.Exists(Path.Combine(dir, "outro.txt"))) throw new Exception("apagou o que nao e gravacao");
        }
        finally { Directory.Delete(dir, true); }
    }

    private static void TestTimeFlowValueText()
    {
        Eq("1234 · 0x04D2", FlowRecording.ValueText("d204"), "word");
        Eq("255 · 0xFF", FlowRecording.ValueText("ff"), "byte");
        Eq("01 02 03", FlowRecording.ValueText("010203"), "3 bytes");
        Eq("?", FlowRecording.ValueText(""), "sem valor");
        Eq("4294967295", FlowRecording.Number("ffffffff")?.ToString() ?? "", "dword");
        Eq("20", TimelineView.RulerStep(100).ToString(), "regua: passo de ~1/8");
    }

    /// <summary>O criterio pelo modelo: bloco a bloco ida e volta visita exatamente os trechos que o nucleo
    /// gravou; frame a frame, exatamente as passagens pelo marcador sugerido; reproduzir anda de frame em frame
    /// ate o fim.</summary>
    private static void TestTimeFlowStepsBlocksFramesAndPlay()
    {
        if (TimeFlowInput() is not var (file, expect)) { Console.WriteLine("  (sem gravacao: ASMDBG_TFLOW_TEST)"); return; }
        using var backend = new Backend();
        var rec = Pump(FlowRecording.Open(backend, file));
        var runs = Longs(expect["runs"]);
        var frames = Longs(expect["frames"]);
        long now = expect["now"]!.GetValue<long>();
        Eq(now.ToString(), rec.NowTick.ToString(), "fim da gravacao");
        Eq(expect["suggested"]!.GetValue<long>().ToString(), rec.FrameAddr?.ToString() ?? "", "marcador sugerido");
        Eq(string.Join(",", frames), string.Join(",", rec.Frames), "frames");

        var visited = new List<long>();
        long t = rec.BaseTick;
        while (t < now)
        {
            visited.Add(t);
            var at = Pump(rec.At(t, 2));
            if (at.Run!.Tick != t) throw new Exception($"tick {t}: trecho atual comeca em {at.Run.Tick}");
            t = rec.NextBlock(at);
        }
        Eq(string.Join(",", runs), string.Join(",", visited), "proximo bloco visita cada trecho");
        var back = new List<long>();
        t = now;
        while (t > rec.BaseTick)
        {
            t = rec.PrevBlock(Pump(rec.At(t, 2)));
            back.Add(t);
        }
        back.Reverse();
        Eq(string.Join(",", runs), string.Join(",", back), "bloco anterior volta por cada trecho");
        // no meio de um trecho, bloco anterior vai ao inicio dele
        long mid = runs[1] + 1;
        if (mid < runs[2]) Eq(runs[1].ToString(), rec.PrevBlock(Pump(rec.At(mid, 2))).ToString(), "inicio do trecho atual");

        var byFrame = new List<long>();
        for (long? f = rec.NextFrame(rec.BaseTick); f != null; f = rec.NextFrame(f.Value)) byFrame.Add(f.Value);
        Eq(string.Join(",", frames), string.Join(",", byFrame), "proximo frame");
        var backFrames = new List<long>();
        for (long? f = rec.PrevFrame(now); f != null; f = rec.PrevFrame(f.Value)) backFrames.Add(f.Value);
        backFrames.Reverse();
        Eq(string.Join(",", frames), string.Join(",", backFrames), "frame anterior");
        var played = new List<long>();
        for (long? p = rec.PlayStep(rec.BaseTick); p != null; p = rec.PlayStep(p.Value)) played.Add(p.Value);
        Eq(string.Join(",", frames.Append(now)), string.Join(",", played), "reproduzir: frame a frame ate o fim");
        Eq("3", rec.FrameNumber(frames[2]).ToString(), "numero do frame");

        // sem marcador: a reproducao anda 1/600 da gravacao por passo e chega ao fim
        Pump(rec.SetFrameMarker((long?)null));
        int steps = 0;
        for (long? p = rec.PlayStep(rec.BaseTick); p != null; p = rec.PlayStep(p.Value)) steps++;
        if (steps < 1 || steps > 601) throw new Exception($"reproduzir sem marcador: {steps} passos");
    }

    /// <summary>A janela sozinha: abre o arquivo, mostra a posicao, anda e mostra valores e ultima escrita
    /// iguais aos do nucleo.</summary>
    private static void TestTimeFlowWindowStandalone()
    {
        if (TimeFlowInput() is not var (file, expect)) { Console.WriteLine("  (sem gravacao: ASMDBG_TFLOW_TEST)"); return; }
        var runs = Longs(expect["runs"]);
        var frames = Longs(expect["frames"]);
        long now = expect["now"]!.GetValue<long>();
        using var form = new TimeFlowForm(null) { Size = new Size(1600, 960), StartPosition = FormStartPosition.Manual, Location = new Point(-3000, -3000) };
        form.Show();
        Pump(form.OpenFile(file));
        if (!form.PositionText.StartsWith("FRAME 0 · bloco 1/", StringComparison.Ordinal)) throw new Exception("posicao inicial: " + form.PositionText);
        if (!form.Text.Contains(Path.GetFileName(file))) throw new Exception("titulo: " + form.Text);
        Pump(form.Step(1, frame: false));
        Eq(runs[1].ToString(), form.CursorTick.ToString(), "→ proximo bloco");
        int k = frames.FindIndex(f => f > runs[1]);
        Pump(form.Step(1, frame: true));
        Eq(frames[k].ToString(), form.CursorTick.ToString(), "⇧→ proximo frame");
        if (!form.PositionText.StartsWith($"FRAME {k + 1} ", StringComparison.Ordinal)) throw new Exception("no frame: " + form.PositionText);
        Pump(form.Step(1, frame: true));
        Pump(form.Step(-1, frame: true));
        Eq(frames[k].ToString(), form.CursorTick.ToString(), "⇧← frame anterior");
        Pump(form.Step(-1, frame: false));
        if (form.CursorTick >= frames[k] || !runs.Contains(form.CursorTick)) throw new Exception("← bloco anterior: " + form.CursorTick);

        // valores: a variavel conhecida no tick esperado
        string name = expect["variable"]!.GetValue<string>();
        long tick = expect["value_tick"]!.GetValue<long>();
        Pump(form.MoveTo(tick));
        var row = form.StateView.Rows.FirstOrDefault(r => r.Variable.Name == name) ?? throw new Exception($"{name} fora do Estado");
        Eq(FlowRecording.ValueText(expect["value_hex"]!.GetValue<string>()), row.Value, "valor no Estado");
        if (row.Changes == null || row.Changes.Count != expect["changes"]!.GetValue<int>()) throw new Exception($"mudancas de {name}: {row.Changes?.Count}");
        form.StateView.Select(form.StateView.Rows.ToList().IndexOf(row));
        Pump(Task.Delay(300));
        Pump(form.MoveTo(now));
        if (!form.PositionText.StartsWith("FIM", StringComparison.Ordinal)) throw new Exception("no fim: " + form.PositionText);
        if (form.ScreenView.Mode != expect["end_mode"]!.GetValue<int>()) throw new Exception($"modo da tela no fim: {form.ScreenView.Mode}");

        // reproduzir pela janela: o timer anda frame a frame
        Pump(form.MoveTo(frames[^3]));
        form.TogglePlay();
        var end = DateTime.UtcNow.AddSeconds(30);
        while (form.Playing && DateTime.UtcNow < end) { Application.DoEvents(); Thread.Sleep(5); }
        Eq(now.ToString(), form.CursorTick.ToString(), "reproduzir chega ao fim e para");
        form.Close();
    }

    /// <summary>FX2: A × B na janela sozinha, sobre uma gravacao do exemplo restartdemo (ASMDBG_TFLOW_COMPARE e
    /// ASMDBG_TFLOW_COMPARE_EXPECT, de tests/test_timeflow_ui.py): alinhamento sugerido, a divergencia com os dois
    /// valores e a ultima escrita, e os botoes do cartao levam aos pontos que o nucleo respondeu.</summary>
    private static void TestTimeFlowCompareWindow() => CompareWindow("ASMDBG_TFLOW_COMPARE", "ASMDBG_TFLOW_COMPARE_EXPECT");

    /// <summary>FX3c: o mesmo A × B numa gravacao x86-64 do exemplo restartdemo64 (programa de console, dois
    /// ball_counter em unidades diferentes), com o painel de dados no lugar da tela.</summary>
    private static void TestTimeFlowAbX64Window() => CompareWindow("ASMDBG_TFLOW64_COMPARE", "ASMDBG_TFLOW64_COMPARE_EXPECT");

    /// <summary>FX3c2: um caso real gravado por tests/test_timeflow_bricksmash.py (ASMDBG_TFLOW_REAL e
    /// ASMDBG_TFLOW_REAL_EXPECT): alinhado pela funcao escolhida na lista, a divergencia do indice aparece com a escrita
    /// que ele mandou para outro lugar, e o botao do cartao leva a essa escrita em B.</summary>
    private static void TestTimeFlowRealCaseWindow()
    {
        string? file = Environment.GetEnvironmentVariable("ASMDBG_TFLOW_REAL");
        string? expectFile = Environment.GetEnvironmentVariable("ASMDBG_TFLOW_REAL_EXPECT");
        if (file == null || expectFile == null || !File.Exists(file)) { Console.WriteLine("  (sem gravacao: ASMDBG_TFLOW_REAL)"); return; }
        var expect = (JsonObject)JsonNode.Parse(File.ReadAllText(expectFile))!;
        string Str(string k) => expect[k]!.GetValue<string>();
        using var form = new TimeFlowForm(null) { Size = new Size(1600, 960), StartPosition = FormStartPosition.Manual, Location = new Point(-3000, -3000) };
        form.Show();
        Pump(form.OpenFile(file));
        Pump(form.EnterCompare(expect["align"]!.GetValue<long>()));
        var cmp = form.Comparison ?? throw new Exception("nao entrou em A × B: " + form.Status);
        Eq(Str("align_name"), cmp.Align, "alinhamento escolhido");
        var div = cmp.Divergences.FirstOrDefault(d => d.Symbol == Str("symbol"))
                  ?? throw new Exception("divergencias: " + string.Join(",", cmp.Divergences.Select(d => d.Symbol)));
        Eq($"{Str("a_hex")} {Str("b_hex")}", $"{div.A.Hex} {div.B.Hex}", "valores A e B");
        var moved = div.Moved ?? throw new Exception("sem a escrita que foi para outro lugar");
        Eq($"{Str("moved_a")} {Str("moved_b")}", $"{moved.A.Place} {moved.B.Place}", "lugares da escrita em A e B");
        var lines = StateView.DivergenceLines(cmp, div);
        string expected = $"Por isso a mesma escrita foi para outro lugar: {Str("moved_src")} ({Str("moved_text")}) escreveu em "
                          + $"{Str("moved_a")} em A e em {Str("moved_b")} em B";
        if (lines.Count < 2 || !lines[1].StartsWith(expected, StringComparison.Ordinal)) throw new Exception("cartao: " + string.Join(" | ", lines));
        Pump(form.OnDivergence(div, "moved"));
        Eq($"b {expect["moved_b_tick"]!.GetValue<long>()}", $"{form.Side} {form.TickB}", "Escrita em B");
        Pump(form.OnDivergence(div, "point"));
        Eq($"a {div.A.Tick} {div.B.Tick}", $"{form.Side} {form.TickA} {form.TickB}", "Ir ao ponto");
    }

    /// <summary>FX4b2: escritas fora do codigo do projeto numa gravacao x86-64 (ASMDBG_TFLOW_OUTSIDE e
    /// ASMDBG_TFLOW_OUTSIDE_EXPECT, de tests/test_timeflow_ui.py): a variavel que uma DLL escreve aparece com ⚠ no
    /// Estado, a ultima escrita no ponto pausado diz que veio de fora e aponta a chamada que recebeu o endereco, e
    /// dentro do intervalo em que a escrita aconteceu o valor fica marcado como possivelmente desatualizado.</summary>
    private static void TestTimeFlowOutsideWindow()
    {
        string? file = Environment.GetEnvironmentVariable("ASMDBG_TFLOW_OUTSIDE");
        string? expectFile = Environment.GetEnvironmentVariable("ASMDBG_TFLOW_OUTSIDE_EXPECT");
        if (file == null || expectFile == null || !File.Exists(file)) { Console.WriteLine("  (sem gravacao: ASMDBG_TFLOW_OUTSIDE)"); return; }
        var expect = (JsonObject)JsonNode.Parse(File.ReadAllText(expectFile))!;
        long L(string k) => expect[k]!.GetValue<long>();
        string Str(string k) => expect[k]!.GetValue<string>();
        using var form = new TimeFlowForm(null) { Size = new Size(1600, 960), StartPosition = FormStartPosition.Manual, Location = new Point(-3000, -3000) };
        form.Show();
        Pump(form.OpenFile(file));
        var rows = form.StateView.Rows.ToList();
        var row = rows.FirstOrDefault(r => r.Variable.Name == Str("symbol"))
                  ?? throw new Exception("fora do Estado: " + string.Join(",", rows.Select(r => r.Variable.Name)));
        if (!row.Outside) throw new Exception("sem ⚠ no Estado");
        if (rows.Any(r => r.Variable.Name == "counter" && r.Outside)) throw new Exception("counter com ⚠");
        form.StateView.Select(rows.IndexOf(row));
        Pump(Task.Delay(300));
        Pump(form.MoveTo(L("pause")));
        if (row.Stale) throw new Exception("desatualizado no ponto pausado");
        var lines = form.StateView.LastWriteLines;
        Eq(FlowRecording.OutsideTitle, lines.FirstOrDefault() ?? "", "ultima escrita no ponto pausado (modo Gravação: sem a letra do lado)");
        if (!lines.Contains(Str("writer"))) throw new Exception("escritor: " + string.Join(" | ", lines));
        if (!lines.Contains(FlowRecording.OutsideExact)) throw new Exception("aviso: " + string.Join(" | ", lines));
        Pump(form.MoveTo(L("inside")));
        if (!row.Stale) throw new Exception("valor no intervalo sem marca");
        lines = form.StateView.LastWriteLines;
        if (!lines.Any(l => l.StartsWith("⚠  pode estar desatualizado", StringComparison.Ordinal)) || !lines.Contains(Str("writer")))
            throw new Exception("no intervalo: " + string.Join(" | ", lines));
        form.Close();
    }

    private static void CompareWindow(string fileVariable, string expectVariable)
    {
        string? file = Environment.GetEnvironmentVariable(fileVariable);
        string? expectFile = Environment.GetEnvironmentVariable(expectVariable);
        if (file == null || expectFile == null || !File.Exists(file)) { Console.WriteLine($"  (sem gravacao: {fileVariable})"); return; }
        var expect = (JsonObject)JsonNode.Parse(File.ReadAllText(expectFile))!;
        long L(string k) => expect[k]!.GetValue<long>();
        string Str(string k) => expect[k]!.GetValue<string>();
        string Opt(string k, string fallback) => expect[k]?.GetValue<string>() ?? fallback;
        string symbol = Opt("symbol", "ball_counter");
        bool isX64 = expect["x64"]?.GetValue<bool>() == true;
        using var form = new TimeFlowForm(null) { Size = new Size(1600, 960), StartPosition = FormStartPosition.Manual, Location = new Point(-3000, -3000) };
        form.Show();
        Pump(form.OpenFile(file));
        if (form.Comparison != null) throw new Exception("abriu ja comparando");
        Pump(form.EnterCompare(null));
        var cmp = form.Comparison ?? throw new Exception("nao entrou em A × B: " + form.Status);
        Eq("setup_round", cmp.Align, "alinhamento sugerido");
        Eq($"{L("a_from")}-{L("a_to")} {L("b_from")}-{L("b_to")}", $"{cmp.A.From}-{cmp.A.To} {cmp.B.From}-{cmp.B.To}", "trechos A e B");
        Eq(symbol, string.Join(",", cmp.Divergences.Select(d => d.Symbol)), "divergencias");
        var div = cmp.Divergences[0];
        Eq($"{Str("a_hex")} {Str("b_hex")}", $"{div.A.Hex} {div.B.Hex}", "valores A e B");
        var lines = StateView.DivergenceLines(cmp, div);
        if (!lines[0].Contains("como índice") || !lines[0].Contains("condição de laço")) throw new Exception("uso: " + lines[0]);
        if (!lines[1].Contains("só A o executou") || !lines[1].Contains(Opt("only_write", "ball_speed = 3"))) throw new Exception("so A: " + lines[1]);
        string lastB = $"Em B o valor vem da última escrita, {Str("last_b_src")} ({Opt("last_b_text", "inc word [ball_counter]")})";
        if (!lines.Any(l => l.StartsWith(lastB, StringComparison.Ordinal))) throw new Exception("ultima escrita em B: " + string.Join(" | ", lines));
        if (!form.TopView.AlignText.Contains("setup_round") || form.TopView.CardBTitle == null) throw new Exception("topo: " + form.TopView.AlignText);

        Pump(form.OnDivergence(div, "point"));
        Eq($"a {L("a_tick")} {L("b_tick")}", $"{form.Side} {form.TickA} {form.TickB}", "Ir ao ponto: A e B no mesmo ponto");
        var row = form.StateView.Rows.FirstOrDefault(r => r.Variable.Name == symbol) ?? throw new Exception(symbol + " fora do Estado");
        Eq($"{Str("a_hex")} {Str("b_hex")}", $"{row.HexA} {row.HexB}", "Estado: colunas A e B");
        if (isX64 && (!form.DataPanel.Visible || form.DataPanel.Rows.Count == 0 || form.CaptureScreenB.Visible))
            throw new Exception("console x86-64 em A × B: o painel de dados deveria mostrar as escritas do lado ativo");
        var at = form.CompareAtNow!;
        var col = at.Columns[at.Current!.Value];
        if (col.A == null || col.B == null || col.A.Start != col.B.Start) throw new Exception("coluna atual nao alinhada");

        Pump(form.OnDivergence(div, "only"));
        Eq(L("only_from").ToString(), form.TickA.ToString(), "Trecho que so A executou");
        at = form.CompareAtNow!;
        if (at.Columns[at.Current!.Value].B != null) throw new Exception("no trecho so de A a coluna tem B");
        int bodyLine = (int)L("only_line");
        if (form.CodeView.HitsA(bodyLine) == 0 || form.CodeView.HitsB(bodyLine) != 0) throw new Exception($"passagens A/B da linha {bodyLine}");
        if (form.CompareLanesView.OneSided == 0) throw new Exception("fluxo sem a faixa 'só um executou'");

        Pump(form.MoveTo('b', cmp.B.From));
        Eq($"b {cmp.A.From} {cmp.B.From}", $"{form.Side} {form.TickA} {form.TickB}", "clique em B: A acompanha");
        Pump(form.Step(-1, frame: false));
        if (form.TickB < cmp.B.From) throw new Exception("bloco anterior saiu do trecho B");

        Pump(form.OnDivergence(div, "write"));
        // FX4d: o A × B cobre a gravacao inteira; a escrita antes de B fica fora de A e B, no fluxo normal
        if (form.Comparison == null) throw new Exception("ultima escrita antes de B saiu do A × B");
        Eq(L("last_b_tick").ToString(), form.CursorTick.ToString(), "Ultima escrita em B");
        if (form.InPass != (cmp.SideAt(L("last_b_tick")) != null)) throw new Exception("ultima escrita: dentro/fora da parte alinhada");
        Pump(form.ToggleCompare());
        if (form.Comparison != null) throw new Exception("⇄ comparando deveria sair do A × B");
        Pump(form.ToggleCompare());
        Eq($"{cmp.A.From} {cmp.B.From}", $"{form.Comparison?.A.From} {form.Comparison?.B.From}", "⇄ volta a mesma comparacao");

        Pump(form.AddMark(L("a_tick"), "aqui"));
        if (!form.Recording!.Marks.Any(m => m.Tick == L("a_tick") && m.Label == "aqui")) throw new Exception("marca");
        form.Close();
    }
}
