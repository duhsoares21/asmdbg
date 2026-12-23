using System.Runtime.InteropServices;
using AsmdbgUI;
using TimeFlow;

namespace AsmdbgUI.Tests;

/// <summary>FX4d: o caminho do usuario numa gravacao x86-64 ao vivo (examples/restartlive64, tres rodadas; o programa vem de
/// tests/test_timeflow_ui.py em ASMDBG_TFLOW_LIVE_PROGRAM): gravar, Pausar e revisar, continuar ate o programa terminar
/// (a revisao abre sozinha), clicar no FLUXO, comparar A × B na gravacao inteira (passagens marcadas, A e B alinhados
/// dentro delas, fluxo normal fora e depois do corte), sair por Esc, pelo menu do cartao e pelo C, salvar e reabrir.
/// ASMDBG_TFLOW_SHOTS = pasta para as capturas de cada etapa (conferencia visual).</summary>
internal static partial class Program
{
    [DllImport("user32.dll")] private static extern IntPtr SendMessage(IntPtr hWnd, int msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] private static extern bool PostMessage(IntPtr hWnd, int msg, IntPtr wParam, IntPtr lParam);

    private static void Shot(Form f, string name)
    {
        string? dir = Environment.GetEnvironmentVariable("ASMDBG_TFLOW_SHOTS");
        if (dir == null) return;
        Application.DoEvents();
        using var bmp = new Bitmap(f.Width, f.Height);
        f.DrawToBitmap(bmp, new Rectangle(0, 0, f.Width, f.Height));
        bmp.Save(Path.Combine(dir, name + ".png"));
    }

    /// <summary>Pinta o controle (fora da tela o Windows nao manda WM_PAINT) para ter as caixas dos nos.</summary>
    private static void PaintNow(Control c)
    {
        using var bmp = new Bitmap(Math.Max(1, c.Width), Math.Max(1, c.Height));
        c.DrawToBitmap(bmp, new Rectangle(0, 0, bmp.Width, bmp.Height));
    }

    /// <summary>Clique de verdade (WM_LBUTTONDOWN/UP pela fila do controle) no ponto.</summary>
    private static void Click(Control c, Point p)
    {
        const int Down = 0x0201, Up = 0x0202;
        IntPtr at = (IntPtr)((p.Y << 16) | (p.X & 0xFFFF));
        SendMessage(c.Handle, Down, (IntPtr)1, at);
        SendMessage(c.Handle, Up, IntPtr.Zero, at);
    }

    private static Point Mid(Rectangle r) => new(r.X + r.Width / 2, r.Y + r.Height / 2);

    private static void TestTimeFlowWholeRecording()
    {
        string? program = Environment.GetEnvironmentVariable("ASMDBG_TFLOW_LIVE_PROGRAM");
        if (program == null || !File.Exists(program)) { Console.WriteLine("  (sem programa: ASMDBG_TFLOW_LIVE_PROGRAM)"); return; }
        var form = ShowForm(new TimeFlowForm(null, new LiveStart(program, ["3", "60"], 16, 0)));
        form.Size = new Size(1600, 960);
        string saved = Path.Combine(Path.GetTempPath(), $"asmdbg-tfwhole-{Environment.ProcessId}.tflow");
        try
        {
            // gravar, Pausar e revisar, continuar, o programa termina e a revisao abre sozinha
            PumpUntil(() => form.IsLive && form.LiveStatus != null, "ao vivo");
            Pump(Task.Delay(300));
            Pump(form.ToggleLivePause());
            if (form.IsLive || form.Recording == null) throw new Exception("pausar e revisar");
            Pump(form.ToggleLivePause());
            PumpUntil(() => form.LiveEnded && form.Recording != null && !form.IsLive, "o programa terminar", 30, () => form.Status);
            var rec = form.Recording!;
            long baseTick = rec.BaseTick, now = rec.NowTick;
            if (!form.Status.StartsWith("o programa terminou", StringComparison.Ordinal)) throw new Exception("revisao automatica: " + form.Status);
            if (form.TopView.CardTitle.StartsWith("A ·", StringComparison.Ordinal)) throw new Exception("modo Gravação com a letra A: " + form.TopView.CardTitle);
            Shot(form, "1-revisao");

            // FLUXO (item 3): clicar num no leva ao trecho dele, e o no clicado vira o atual no mesmo lugar
            Pump(form.MoveTo(rec.BaseTick + (now - rec.BaseTick) / 2));
            var lanes = form.LanesView;
            PaintNow(lanes);
            var cur = lanes.CurrentBox;
            var target = lanes.Nodes.Where(n => n.Run.Tick != form.CursorTick && Math.Abs(n.Box.X - cur.X) > 40)
                .OrderBy(n => Math.Abs(n.Box.X - cur.X - 120)).First();
            Click(lanes, Mid(target.Box));
            PumpUntil(() => form.CursorTick == target.Run.Tick, "clique no FLUXO", 10, () => $"cursor {form.CursorTick}, alvo {target.Run.Tick}");
            Pump(Task.Delay(300));          // o resto do ponto (estado, fluxo) chega depois do cursor
            PaintNow(lanes);
            if (Math.Abs(Mid(lanes.CurrentBox).X - Mid(target.Box).X) > 3)
                throw new Exception($"o no clicado deveria ficar onde estava: {Mid(target.Box).X} -> {Mid(lanes.CurrentBox).X}");
            Shot(form, "2-clique-fluxo");

            // A × B (item 4): a gravacao inteira, com as tres passagens por setup_round marcadas
            Pump(form.EnterCompare(null));
            var cmp = form.Comparison ?? throw new Exception("nao entrou em A × B: " + form.Status);
            Eq("setup_round", cmp.Align, "alinhamento");
            Eq("3", form.TimeView.Passes.Count.ToString(), "passagens marcadas na linha do tempo");
            if (cmp.Truncated || cmp.AlignedToA != cmp.A.To || cmp.AlignedToB != cmp.B.To) throw new Exception("trechos inteiros alinhados");
            if (!form.InPass || form.Side != 'a' || !form.CompareLanesView.Visible || form.LanesView.Visible) throw new Exception("dentro de A: fluxo alinhado");
            if (!form.WholeButton.Visible || form.WholeButton.Compact || form.WholeButton.Text != "Gravação completa") throw new Exception("saida do A × B invisivel");
            Shot(form, "3-ab-dentro");
            // A × B dentro de B: clicar no no de B no fluxo alinhado
            Pump(form.MoveTo(cmp.B.From + 5));
            if (!form.InPass || form.Side != 'b') throw new Exception("dentro de B: lado b");
            // fora de A e B (a 3a rodada): o fluxo normal, sem valor de B, e o cursor nao fica preso no trecho
            var third = form.TimeView.Passes[2];
            Pump(form.MoveTo((third.From + third.To) / 2));
            if (form.Comparison == null || form.InPass || !form.LanesView.Visible || form.CompareLanesView.Visible)
                throw new Exception("fora de A e B: fluxo normal ainda comparando");
            if (form.StateView.Rows.Any(r => r.HexB.Length > 0)) throw new Exception("fora de A e B nao ha valor de B");
            if (!form.PositionText.Contains("fora de A e B", StringComparison.Ordinal)) throw new Exception("posicao fora: " + form.PositionText);
            Shot(form, "4-ab-fora");
            Pump(form.MoveTo(cmp.A.From));
            Pump(form.Step(-1, frame: false));
            if (form.CursorTick >= cmp.A.From || form.InPass) throw new Exception($"bloco anterior ao inicio de A ficou preso: {form.CursorTick}");
            Pump(form.MoveTo(cmp.A.To - 1));
            Pump(form.Step(1, frame: false));
            if (!form.InPass || form.Side != 'b') throw new Exception("do fim de A o proximo bloco entra em B");

            // trecho cortado no limite de pedacos: alinhado ate o corte, depois fluxo normal (listrado na linha do tempo)
            rec.CompareMaxRuns = 20;
            Pump(form.CompareStretches(cmp.A, cmp.B));
            var cut = form.Comparison!;
            if (!cut.Truncated || cut.AlignedToA <= cut.A.From || cut.AlignedToA >= cut.A.To) throw new Exception($"corte: {cut.AlignedToA} em {cut.A.From}-{cut.A.To}");
            Pump(form.MoveTo(cut.AlignedToA - 1));
            if (!form.InPass) throw new Exception("antes do corte: alinhado");
            Pump(form.MoveTo(cut.AlignedToA));
            if (form.InPass || !form.PositionText.Contains("A depois da parte alinhada", StringComparison.Ordinal)) throw new Exception("depois do corte: " + form.PositionText);
            Shot(form, "5-ab-corte");
            rec.CompareMaxRuns = null;
            Pump(form.CompareStretches(cmp.A, cmp.B));

            // sair (item 1): Esc, menu do cartao, C; o cursor fica, o fluxo e o codigo voltam a gravacao inteira
            long at = cmp.A.From + 10;
            Pump(form.MoveTo(at));
            PostMessage(form.Handle, 0x0100, (IntPtr)(int)Keys.Escape, IntPtr.Zero);
            PumpUntil(() => form.Comparison == null, "Esc sai do A × B", 10);
            PumpUntil(() => form.Status.StartsWith("gravação completa", StringComparison.Ordinal), "aviso da saida", 10, () => form.Status);
            if (form.CursorTick != at || form.WholeButton.Visible || !form.LanesView.Visible || form.CodeView.IsCompare) throw new Exception("depois do Esc");
            if (form.TopView.CardBTitle != null || form.TimeView.Passes.Count != 0) throw new Exception("topo/linha do tempo ainda comparando");
            Shot(form, "6-saiu");
            Pump(form.ToggleCompare());
            if (form.Comparison == null) throw new Exception("C volta a comparar");
            using (var menu = form.StretchMenu('b') ?? throw new Exception("sem menu do cartao B"))
            {
                var item = menu.Items.OfType<ToolStripMenuItem>().First();
                Eq(TimeFlowForm.WholeItem, item.Text, "primeiro item do menu do cartao");
                item.PerformClick();
            }
            PumpUntil(() => form.Comparison == null, "menu do cartao sai do A × B", 10);
            Pump(form.ToggleCompare());
            Pump(form.ToggleCompare());
            if (form.Comparison != null) throw new Exception("C comparando sai do A × B");

            // salvar depois de comparar e reabrir (item 2): a gravacao inteira, sem comparacao
            Pump(form.Recording!.Save(saved));
            Eq(Path.GetFileName(saved), form.Recording.WhereText, "onde a gravacao esta depois de salvar");
            form.Close();
            var again = ShowForm(new TimeFlowForm(null));
            again.Size = new Size(1600, 960);
            try
            {
                Pump(again.OpenFile(saved));
                var r2 = again.Recording!;
                Eq($"{baseTick} {now}", $"{r2.BaseTick} {r2.NowTick}", "reaberta inteira");
                if (again.Comparison != null || again.CompareLanesView.Visible || again.TimeView.Passes.Count != 0) throw new Exception("reabriu comparando");
                if (!again.PositionText.StartsWith("FRAME 0 · bloco 1/", StringComparison.Ordinal)) throw new Exception("posicao ao reabrir: " + again.PositionText);
                Eq(Path.GetFileName(program), again.TopView.CardTitle, "cartao da gravacao reaberta (sem A)");
                Shot(again, "7-reaberta");

                // trocar o marcador de frame no TimeFlow regrava o arquivo aberto: reabrir mostra o novo (FX4d, depois)
                Eq("36", r2.Frames.Count.ToString(), "frames pelo marcador gravado (.frame de play_round, 12 por rodada)");
                string main = r2.Sources.First(s => s.EndsWith("main.asm", StringComparison.OrdinalIgnoreCase));
                int label = File.ReadAllLines(main).ToList().FindIndex(l => l.StartsWith("setup_round:", StringComparison.Ordinal)) + 1;
                Pump(again.ChangeFrame(null, main, label));
                Eq("3", r2.Frames.Count.ToString(), "frames por setup_round (linha de rotulo: a instrucao abaixo)");
                if (!again.Status.Contains("salvo em " + Path.GetFileName(saved), StringComparison.Ordinal)) throw new Exception("aviso da troca: " + again.Status);
                if (!again.FrameChip.Contains("setup_round", StringComparison.Ordinal)) throw new Exception("chip do marcador: " + again.FrameChip);
                Shot(again, "8-marcador-trocado");
            }
            finally { again.Close(); }
            var reopened = ShowForm(new TimeFlowForm(null));
            try
            {
                Pump(reopened.OpenFile(saved));
                Eq("3", reopened.Recording!.Frames.Count.ToString(), "reaberto com o marcador trocado");
                if (!reopened.FrameChip.Contains("setup_round", StringComparison.Ordinal)) throw new Exception("chip ao reabrir: " + reopened.FrameChip);
            }
            finally { reopened.Close(); }
        }
        finally
        {
            if (!form.IsDisposed) form.Close();
            File.Delete(saved);
        }
    }
}
