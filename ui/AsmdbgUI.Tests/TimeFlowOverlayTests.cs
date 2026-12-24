using AsmdbgUI;
using TimeFlow;

namespace AsmdbgUI.Tests;

/// <summary>FX4e: o overlay da tela do TimeFlow — valores fixados numa coluna ao lado da captura, ligados ao ponto que o
/// usuario clicou na imagem (sem coordenadas do programa), mudanças do frame, rastro, fantasma de B, aviso de captura
/// anterior ao ponto, e o estado guardado no .tflow e por programa.</summary>
internal static partial class Program
{
    /// <summary>O modelo do overlay sem gravacao: grupos (juntar, separar, remover), linhas com valor, mudou, fantasma e
    /// rastro, e o estado em JSON.</summary>
    private static void TestTimeFlowOverlayModel()
    {
        var view = new ViewState();
        view.SetPoint("ball", 0.25, 0.5);
        view.SetPoint("score", 0.9, 0.1);
        view.Join("speed", view.GroupOf("ball")!);
        view.Join("score", view.GroupOf("ball")!);
        Eq("ball:speed,score", string.Join("|", view.Groups.Select(g => g.Name + ":" + string.Join(",", g.Members))), "juntar (score sai do proprio grupo)");
        view.Leave("ball");
        Eq("speed:score 0.25", string.Join("|", view.Groups.Select(g => $"{g.Name}:{string.Join(",", g.Members)} {g.X.ToString(System.Globalization.CultureInfo.InvariantCulture)}")),
            "separar o nome: o primeiro membro vira o nome, no mesmo ponto");
        view.Values = false;
        view.Pinned = ["speed", "score", "0x10,4"];
        var back = ViewState.FromJson(view.ToJson())!;
        Eq(view.ToJson(), back.ToJson(), "estado em JSON ida e volta");
        if (back.Values || !back.Trail || back.GroupOf("score")?.Name != "speed") throw new Exception("estado lido: " + back.ToJson());
        if (ViewState.FromJson("{nao e json") != null || ViewState.FromJson("") != null) throw new Exception("texto invalido deveria dar null");

        static StateRow Row(string name, string a, string b, params (long Tick, string Hex)[] changes) => new(new SymbolInfo(name, name.Length * 16, a.Length / 2))
        {
            HexA = a, HexB = b, InitialHex = "00000000", Changes = changes.Select(c => new ChangeInfo(c.Tick, c.Hex, "", "", "program")).ToList(),
        };
        var rows = new List<StateRow>
        {
            Row("x", "03000000", "05000000", (10, "01000000"), (20, "02000000"), (30, "03000000"), (40, "05000000")),
            Row("y", "07000000", "07000000"),
            Row("z", "01000000", "01000000", (33, "01000000")),
            Row("w", "02000000", "02000000", (34, "02000000")),
        };
        var v = new ViewState();
        v.SetPoint("x", 0.5, 0.5);
        v.Join("y", v.GroupOf("x")!);
        v.Groups.Add(new OverlayGroup { Name = "w" });       // sem ponto: nao aparece, mas nao e \"solto\"
        var a = OverlayFrame.Build(v, rows, r => r.Variable.Name, 31, 35, useB: false, ghost: true, "nota");
        Eq("x", string.Join("|", a.Boxes.Select(b => b.Group)), "so grupos com ponto viram caixa");
        var x = a.Boxes[0].Lines[0];
        Eq("3 · 0x00000003|5 · 0x00000005|True|False", $"{x.Value}|{x.Ghost}|{x.GhostDiffers}|{x.Changed}", "linha de x em A (fantasma de B)");
        Eq("0,1,2,3", string.Join(",", x.Trail), "rastro: valor inicial e as mudancas ate o cursor");
        Eq("z", string.Join("|", a.Loose.Select(l => l.Name)), "mudou neste frame fora dos grupos (w esta num grupo)");
        Eq("nota", a.Note, "aviso");
        var b = OverlayFrame.Build(v, rows, r => r.Variable.Name, 31, 45, useB: true, ghost: false, "");
        var xb = b.Boxes[0].Lines[0];
        Eq("5 · 0x00000005||True", $"{xb.Value}|{xb.Ghost}|{xb.Changed}", "linha de x em B, sem fantasma, mudou (tick 40)");
        if (b.Boxes[0].Lines.Count != 2 || b.Boxes[0].Lines[1].Changed) throw new Exception("y no grupo de x, sem mudar");
    }

    /// <summary>O overlay numa gravacao com janela (examples/timeflowgui): fixar, clicar na imagem e ligar, caixa ao lado com
    /// linha ate o ponto, valores do tick exato com aviso de captura anterior, juntar, mudanças, rastro, camadas, e o estado
    /// no .tflow salvo e por programa.</summary>
    private static void TestTimeFlowX64Overlay()
    {
        string? gui = Environment.GetEnvironmentVariable("ASMDBG_TFLOW64_TEST");
        var expect = X64Expect();
        if (gui == null || expect == null) { Console.WriteLine("  (sem gravacao x86-64: ASMDBG_TFLOW64_TEST)"); return; }
        if (File.Exists(ViewStore.StorePath)) File.Delete(ViewStore.StorePath);
        string saved = Path.Combine(Path.GetTempPath(), $"asmdbg-overlay-{Environment.ProcessId}.tflow");
        var form = ShowForm(new TimeFlowForm(null));
        TimeFlowForm? reopened = null;
        try
        {
            Pump(form.OpenFile(gui));
            var rec = form.Recording!;
            if (!form.View.IsEmpty || form.CaptureScreen.Overlay.Boxes.Count > 0) throw new Exception("overlay deveria comecar vazio");
            if (!form.Layers.Visible || form.Layers.Hint != TimeFlowForm.OverlayHint) throw new Exception($"camadas: {form.Layers.Visible} {form.Layers.Hint}");
            var probe = expect["probes"]!.AsArray().First(p => p!["lag"]!.GetValue<long>() > 0)!;
            long tick = probe["tick"]!.GetValue<long>(), lag = probe["lag"]!.GetValue<long>();
            Pump(form.MoveTo(tick));
            if (Pump(form.PinSpec("frame")) == null || Pump(form.PinSpec("painted")) == null) throw new Exception("fixar frame e painted");
            Eq("frame|painted", string.Join("|", form.View.Pinned), "fixados no estado da janela");
            using (var bmp = new Bitmap(form.CaptureScreen.Width, form.CaptureScreen.Height)) form.CaptureScreen.DrawToBitmap(bmp, new Rectangle(Point.Empty, bmp.Size));
            var menu = form.OverlayMenu(form.CaptureScreen, 0.3, 0.6);
            var items = menu.Items.OfType<ToolStripMenuItem>().Select(i => i.Text).ToList();
            Eq($"● Ligar frame a este ponto|● Ligar painted a este ponto|{TimeFlowForm.PinHereItem}", string.Join("|", items), "menu do clique na imagem");
            menu.Items.OfType<ToolStripMenuItem>().First().PerformClick();
            PumpUntil(() => form.CaptureScreen.Overlay.Boxes.Count == 1, "caixa do grupo frame");
            var box = form.CaptureScreen.Overlay.Boxes[0];
            string frameHex = Pump(rec.Value(rec.ParseVariable("frame")!, tick));
            Eq($"frame 0.3 0.6 {FlowRecording.ValueText(frameHex)}", $"{box.Group} {box.X.ToString(System.Globalization.CultureInfo.InvariantCulture)} {box.Y.ToString(System.Globalization.CultureInfo.InvariantCulture)} {box.Lines[0].Value}",
                "caixa: grupo, ponto e valor do tick exato");
            if (!form.CaptureScreen.Overlay.Note.Contains($"(−{lag})", StringComparison.Ordinal)) throw new Exception("aviso de captura anterior: " + form.CaptureScreen.Overlay.Note);
            if (form.Layers.Hint.Length > 0) throw new Exception("dica some depois do primeiro ponto");
            // pintado: a imagem a esquerda, a caixa na coluna ao lado, ligada ao ponto (que tem a cor do grupo)
            using (var bmp = new Bitmap(form.CaptureScreen.Width, form.CaptureScreen.Height))
            {
                form.CaptureScreen.DrawToBitmap(bmp, new Rectangle(Point.Empty, bmp.Size));
                var img = form.CaptureScreen.ImageRect;
                var placed = form.CaptureScreen.Placed.Single();
                var want = new Point(img.Left + (int)Math.Round(0.3 * img.Width), img.Top + (int)Math.Round(0.6 * img.Height));
                if (placed.Point != want) throw new Exception($"ponto pintado em {placed.Point}, esperado {want}");
                if (placed.Box.Left < img.Right) throw new Exception($"caixa {placed.Box} deveria ficar ao lado da imagem {img}");
                var c = bmp.GetPixel(want.X, want.Y);
                var g = OverlayFrame.Palette[0];
                if (Math.Abs(c.R - g.R) + Math.Abs(c.G - g.G) + Math.Abs(c.B - g.B) > 60) throw new Exception($"ponto sem a cor do grupo: {c}");
                var inBox = bmp.GetPixel(placed.Box.Left + 1, placed.Box.Top + placed.Box.Height / 2);
                if (inBox.R + inBox.G + inBox.B < 60) throw new Exception("caixa nao pintada");
            }
            // juntar painted ao ponto de frame (clique perto do ponto)
            menu = form.OverlayMenu(form.CaptureScreen, 0.305, 0.6);
            var join = menu.Items.OfType<ToolStripMenuItem>().FirstOrDefault(i => i.Text == "＋ Juntar painted ao ponto de frame")
                ?? throw new Exception("menu perto do ponto: " + string.Join("|", menu.Items.OfType<ToolStripMenuItem>().Select(i => i.Text)));
            join.PerformClick();
            PumpUntil(() => form.CaptureScreen.Overlay.Boxes.Single().Lines.Count == 2, "painted no grupo de frame");
            Eq("frame,painted", string.Join(",", form.CaptureScreen.Overlay.Boxes[0].Lines.Select(l => l.Name)), "linhas do grupo");
            // no fim do frame seguinte: os dois mudaram neste frame; o rastro de frame vai ate o valor atual
            long end = rec.NextFrame(rec.NextFrame(tick)!.Value)!.Value - 1;
            Pump(form.MoveTo(end));
            var lines = form.CaptureScreen.Overlay.Boxes[0].Lines;
            if (!lines.All(l => l.Changed)) throw new Exception("mudancas do frame: " + string.Join(",", lines.Select(l => $"{l.Name}={l.Changed}")));
            ulong now = FlowRecording.Number(Pump(rec.Value(rec.ParseVariable("frame")!, end)))!.Value;
            if (lines[0].Trail.Count < 2 || lines[0].Trail[^1] != now) throw new Exception($"rastro: {string.Join(",", lines[0].Trail)} (agora {now})");
            Pump(form.MoveTo(rec.NextFrame(end)!.Value));
            if (form.CaptureScreen.Overlay.Boxes[0].Lines.Any(l => l.Changed)) throw new Exception("no inicio do frame nada mudou ainda");
            // camadas
            form.Layers.Toggle(2);
            if (form.CaptureScreen.Overlay.Trail || form.View.Trail) throw new Exception("rastro desligado");
            form.Layers.Toggle(2);
            if (form.Layers.IsEnabled(3)) throw new Exception("fantasma de B so comparando");
            // guardado por programa e no arquivo salvo
            var stored = ViewStore.Load(rec.Program) ?? throw new Exception("estado nao lembrado por programa");
            Eq("frame:painted", string.Join("|", stored.Groups.Select(x => x.Name + ":" + string.Join(",", x.Members))), "lembrado por programa");
            Pump(rec.Save(saved));
            ViewStore.Save(rec.Program, new ViewState());            // o do arquivo tem prioridade
            reopened = ShowForm(new TimeFlowForm(null));
            Pump(reopened.OpenFile(saved));
            Eq("frame,painted frame:painted 0.3", $"{string.Join(",", reopened.Pinned.Select(p => p.Name))} {string.Join("|", reopened.View.Groups.Select(x => x.Name + ":" + string.Join(",", x.Members)))} {reopened.View.Groups[0].X.ToString(System.Globalization.CultureInfo.InvariantCulture)}",
                "reaberto do .tflow salvo");
            Pump(reopened.MoveTo(tick));
            if (reopened.CaptureScreen.Overlay.Boxes.Count != 1) throw new Exception("overlay do arquivo reaberto");
            Pump(reopened.OpenFile(gui));                              // sem VIEW: o lembrado (vazio agora)
            if (!reopened.View.IsEmpty) throw new Exception("gravacao sem estado deveria usar o lembrado (vazio)");
            ViewStore.Save(rec.Program, stored);
            Pump(reopened.OpenFile(gui));
            if (reopened.View.Groups.Count != 1 || reopened.Pinned.Count != 2) throw new Exception("gravacao sem estado: o lembrado do programa");
            // remover o ponto
            menu = form.OverlayMenu(form.CaptureScreen, 0.3, 0.6);
            menu.Items.OfType<ToolStripMenuItem>().First(i => i.Text == "✕ Remover o ponto de frame").PerformClick();
            PumpUntil(() => form.CaptureScreen.Overlay.Boxes.Count == 0, "ponto removido");
        }
        finally
        {
            form.Close();
            reopened?.Close();
            if (File.Exists(saved)) File.Delete(saved);
            if (File.Exists(ViewStore.StorePath)) File.Delete(ViewStore.StorePath);
        }
    }
}
