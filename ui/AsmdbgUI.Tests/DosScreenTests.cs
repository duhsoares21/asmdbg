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
}
