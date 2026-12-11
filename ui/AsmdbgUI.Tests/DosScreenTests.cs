using System.Reflection;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>X3: Tela DOS (CP437, cores, modo 13h, teclado) e painel de registradores de 16 bits.</summary>
internal static partial class Program
{
    private static void TestDosCp437AndColors()
    {
        if (DosScreenView.Cp437.Length != 256) throw new Exception($"CP437 com {DosScreenView.Cp437.Length} caracteres");
        foreach (var (b, ch) in new (int, char)[] { (0x41, 'A'), (0x7E, '~'), (0x80, 'Ç'), (0xB0, '░'), (0xB3, '│'), (0xC9, '╔'), (0xDB, '█'), (0xE1, 'ß'), (0xFE, '■'), (0x01, '☺') })
            if (DosScreenView.Cp437[b] != ch) throw new Exception($"CP437[{b:X2}] = {DosScreenView.Cp437[b]}, esperado {ch}");
        if (DosScreenView.Cga.Length != 16 || DosScreenView.Cga[1].ToArgb() != Color.FromArgb(0, 0, 0xAA).ToArgb() || DosScreenView.Cga[14].ToArgb() != Color.FromArgb(0xFF, 0xFF, 0x55).ToArgb())
            throw new Exception("paleta CGA");
    }

    private static void TestDosScreenTextAndKeys()
    {
        var sent = new List<(string?, string?)>();
        using var form = new DosScreenForm((text, key) => { sent.Add((text, key)); return Task.CompletedTask; });
        var cells = new byte[80 * 25 * 2];
        for (int i = 0; i < cells.Length; i += 2) { cells[i] = 0x20; cells[i + 1] = 0x07; }
        byte[] hello = [(byte)'O', (byte)'l', 0xA0, 0x20, 0xC9, 0xCD, 0xBB];   // "Olá ╔═╗"
        for (int i = 0; i < hello.Length; i++) { cells[i * 2] = hello[i]; cells[i * 2 + 1] = 0x1E; }
        var res = new JsonObject
        {
            ["mode"] = 3, ["cols"] = 80, ["rows"] = 25, ["cursor"] = new JsonArray(0, 7), ["waiting_input"] = true,
            ["cells"] = Convert.ToBase64String(cells),
        };
        form.SetProgram("prog.com", "executando");
        form.Apply(res);
        if (form.View.RowText(0) != "Olá ╔═╗") throw new Exception("linha 0: " + form.View.RowText(0));
        if (!form.StatusText.Contains("esperando tecla") || !form.StatusText.Contains("texto 80×25") || !form.Text.Contains("prog.com"))
            throw new Exception("status: " + form.StatusText);
        // pintura com texto e cursor
        form.View.Size = new Size(640, 400);
        using (var bmp = new Bitmap(640, 400))
        using (var g = Graphics.FromImage(bmp))
            typeof(Control).GetMethod("OnPaint", BindingFlags.NonPublic | BindingFlags.Instance)!.Invoke(form.View, [new PaintEventArgs(g, new Rectangle(0, 0, 640, 400))]);
        // teclas especiais pelo ProcessCmdKey; texto pelo KeyPress da tela
        var pck = typeof(DosScreenForm).GetMethod("ProcessCmdKey", BindingFlags.NonPublic | BindingFlags.Instance)!;
        foreach (var k in new[] { Keys.Up, Keys.Enter, Keys.F1, Keys.Escape, Keys.Back })
        {
            var msg = new Message();
            if (!(bool)pck.Invoke(form, [msg, k])!) throw new Exception($"{k} nao foi tratado");
        }
        var msg2 = new Message();
        if ((bool)pck.Invoke(form, [msg2, Keys.Control | Keys.C])!) throw new Exception("Ctrl+C nao e tecla do DOS");
        KeyPress.Invoke(form.View, [new KeyPressEventArgs('a')]);
        KeyPress.Invoke(form.View, [new KeyPressEventArgs('\b')]);   // backspace vem pelo ProcessCmdKey
        string got = string.Join(",", sent.Select(s => s.Item1 ?? s.Item2));
        if (got != "up,enter,f1,esc,backspace,a") throw new Exception("teclas: " + got);
        if (DosScreenView.KeyName(Keys.PageDown) != "pgdn" || DosScreenView.KeyName(Keys.A) != null) throw new Exception("KeyName");
    }

    private static void TestDosMode13Bitmap()
    {
        var px = new byte[64000];
        px[0] = 4;
        px[320 * 199 + 319] = 255;
        var pal = Enumerable.Repeat((0, 0, 0), 256).ToList();
        pal[4] = (63, 0, 0);
        pal[255] = (0, 63, 32);
        using var bmp = DosScreenView.Mode13(px, pal);
        if (bmp.Width != 320 || bmp.Height != 200) throw new Exception("tamanho");
        if (bmp.GetPixel(0, 0).ToArgb() != Color.FromArgb(255, 0, 0).ToArgb()) throw new Exception("pixel 0: " + bmp.GetPixel(0, 0));
        var last = bmp.GetPixel(319, 199);
        if (last.R != 0 || last.G != 255 || last.B != 129) throw new Exception("ultimo pixel: " + last);
        using var form = new DosScreenForm((_, _) => Task.CompletedTask);
        var pj = new JsonArray();
        foreach (var (r, g, b) in pal) pj.Add(new JsonArray(r, g, b));
        form.Apply(new JsonObject { ["mode"] = 0x13, ["cursor"] = new JsonArray(0, 0), ["pixels"] = Convert.ToBase64String(px), ["palette"] = pj });
        if (form.View.Mode != 0x13 || !form.StatusText.Contains("modo 13h")) throw new Exception("modo 13h: " + form.StatusText);
    }

    private static void TestRegisterView16Bit()
    {
        if (MainForm.SegOff(0x8105, 0x0800) != "0800:0105" || MainForm.SegOff(0xB8000, 0x0800) != "B8000h") throw new Exception("SegOff");
        var v = new RegisterView { Size = new Size(360, 600) };
        var regs = new List<RegisterView.Reg>
        {
            new("ax", 0x4C00, "19456", true, 4), new("bx", 0, "0", false, 4), new("sp", 0xFFFC, "SS:SP 0800:FFFC", false, 4),
            new("ip", 0x105, "CS:IP 0800:0105", false, 4), new("flags", 0x246, "ZF PF", false, 4),
        };
        v.SetState(regs, [], 0x246, 0x202, null, false);
        using var bmp = new Bitmap(360, 600);
        using var g = Graphics.FromImage(bmp);
        typeof(Control).GetMethod("OnPaint", BindingFlags.NonPublic | BindingFlags.Instance)!.Invoke(v, [new PaintEventArgs(g, new Rectangle(0, 0, 360, 600))]);
        var tower = new StackTower { SpName = "sp" };
        tower.SetCells([new StackTower.Cell(0, 0x0108, "retorno para main.asm:8 (call x)", "", false)]);
        if (tower.SpName != "sp") throw new Exception("SpName");
    }

    /// <summary>X6: fonte 8x16 desenhada em bitmap (celula 8x16, cores do CGA, cursor nas linhas 14-15).</summary>
    private static void TestDosBitmapFontRender()
    {
        var font = new byte[4096];
        for (int y = 0; y < 16; y++) font[0x41 * 16 + y] = 0x81;           // 'A' de teste: colunas 0 e 7
        var cells = new byte[2 * 2 * 2];
        cells[0] = 0x41; cells[1] = 0x1E;                                     // amarelo sobre azul
        cells[2] = 0x20; cells[3] = 0x07;
        cells[6] = 0x20; cells[7] = 0x07;                                     // celula do cursor: cinza sobre preto
        using var bmp = DosScreenView.RenderText(cells, 2, 2, font, 1, 1, cursor: true);
        if (bmp.Width != 16 || bmp.Height != 32) throw new Exception($"tamanho {bmp.Width}x{bmp.Height}");
        if (bmp.GetPixel(0, 3).ToArgb() != DosScreenView.Cga[14].ToArgb()) throw new Exception("primeiro plano");
        if (bmp.GetPixel(3, 3).ToArgb() != DosScreenView.Cga[1].ToArgb()) throw new Exception("fundo");
        if (bmp.GetPixel(10, 16 + 15).ToArgb() != DosScreenView.Cga[7].ToArgb()) throw new Exception("cursor");
        if (bmp.GetPixel(10, 16 + 5).ToArgb() != DosScreenView.Cga[0].ToArgb()) throw new Exception("celula vazia");
        using var form = new DosScreenForm((_, _) => Task.CompletedTask);
        form.View.SetFont(font);
        if (!form.View.BitmapFont) throw new Exception("SetFont");
        form.View.SetFont(new byte[10]);
        if (form.View.BitmapFont) throw new Exception("fonte invalida aceita");
    }

    /// <summary>X6: teclas de hardware pelo WM_KEYDOWN/WM_KEYUP (scancode e E0h), soltas ao perder o foco;
    /// velocidade escolhida vai para o servidor e fica salva.</summary>
    private static void TestDosHardwareKeysAndSpeed()
    {
        var hw = new List<(int, bool, bool)>();
        var speeds = new List<int>();
        using var form = new DosScreenForm((_, _) => Task.CompletedTask,
            (scan, down, ext) => { hw.Add((scan, down, ext)); return Task.CompletedTask; },
            pct => { speeds.Add(pct); return Task.CompletedTask; });
        Message Key(int msg, int scan, bool ext) => Message.Create(IntPtr.Zero, msg, IntPtr.Zero, new IntPtr((scan << 16) | (ext ? 1 << 24 : 0) | 1));
        var a = Key(0x100, 0x1E, false);
        form.View.PreProcessMessage(ref a);
        var up = Key(0x100, 0x48, true);
        form.View.PreProcessMessage(ref up);
        var a2 = Key(0x101, 0x1E, false);
        form.View.PreProcessMessage(ref a2);
        string got = string.Join(",", hw.Select(h => $"{h.Item1:X2}{(h.Item2 ? "+" : "-")}{(h.Item3 ? "e" : "")}"));
        if (got != "1E+,48+e,1E-") throw new Exception("hardware: " + got);
        typeof(DosScreenForm).GetMethod("ReleaseHeld", BindingFlags.NonPublic | BindingFlags.Instance)!.Invoke(form, null);
        if (hw.Last() != (0x48, false, true)) throw new Exception("seta nao foi solta: " + hw.Last());
        form.SetSpeed(25).Wait();
        if (speeds.Last() != 25 || Theme.DosSpeed != 25 || !form.StatusText.Contains("velocidade 25%")) throw new Exception("velocidade: " + form.StatusText);
        form.SetSpeed(0).Wait();
        if (Theme.DosSpeed != 0 || !form.StatusText.Contains("máxima")) throw new Exception("maxima: " + form.StatusText);
    }

    /// <summary>X6: onda quadrada do alto-falante com fase continua; 0 Hz = silencio.</summary>
    private static void TestPcSpeakerWave()
    {
        var buf = new byte[PcSpeaker.Rate / 100];          // 10 ms
        double ph = PcSpeaker.Fill(buf, 0, 1000);
        int edges = 0;
        for (int i = 1; i < buf.Length; i++) if (buf[i] != buf[i - 1]) edges++;
        if (edges is < 18 or > 21) throw new Exception($"1000 Hz em 10 ms: {edges} bordas");
        if (ph is < 0 or >= 1) throw new Exception("fase");
        PcSpeaker.Fill(buf, 0, 0);
        if (buf.Any(b => b != 128)) throw new Exception("silencio");
    }
}
