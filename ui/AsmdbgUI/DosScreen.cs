using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

namespace AsmdbgUI;

/// <summary>Tela do programa DOS (X3): texto 80x25/40x25 com as 16 cores do CGA (memoria B800 do
/// emulador) ou o modo 13h (320x200, 256 cores da paleta do DAC).</summary>
public sealed class DosScreenView : Control
{
    /// <summary>Caracteres da pagina de codigo 437 (a do DOS) em Unicode, um por byte.</summary>
    public const string Cp437 =
        " ☺☻♥♦♣♠•◘○◙♂♀♪♫☼►◄↕‼¶§▬↨↑↓→←∟↔▲▼" +
        " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~⌂" +
        "ÇüéâäàåçêëèïîìÄÅÉæÆôöòûùÿÖÜ¢£¥₧ƒáíóúñÑªº¿⌐¬½¼¡«»" +
        "░▒▓│┤╡╢╖╕╣║╗╝╜╛┐└┴┬├─┼╞╟╚╔╩╦╠═╬╧╨╤╥╙╘╒╓╫╪┘┌█▄▌▐▀" +
        "αßΓπΣσµτΦΘΩδ∞φε∩≡±≥≤⌠⌡÷≈°∙·√ⁿ²■ ";

    public static readonly Color[] Cga =
    [
        Color.FromArgb(0, 0, 0), Color.FromArgb(0, 0, 0xAA), Color.FromArgb(0, 0xAA, 0), Color.FromArgb(0, 0xAA, 0xAA),
        Color.FromArgb(0xAA, 0, 0), Color.FromArgb(0xAA, 0, 0xAA), Color.FromArgb(0xAA, 0x55, 0), Color.FromArgb(0xAA, 0xAA, 0xAA),
        Color.FromArgb(0x55, 0x55, 0x55), Color.FromArgb(0x55, 0x55, 0xFF), Color.FromArgb(0x55, 0xFF, 0x55), Color.FromArgb(0x55, 0xFF, 0xFF),
        Color.FromArgb(0xFF, 0x55, 0x55), Color.FromArgb(0xFF, 0x55, 0xFF), Color.FromArgb(0xFF, 0xFF, 0x55), Color.FromArgb(0xFF, 0xFF, 0xFF),
    ];

    private int _mode = 3, _cols = 80, _rows = 25, _curRow, _curCol;
    private byte[]? _font16;          // X6: fonte 8x16 da pagina 437 (vinda do servidor); null = fonte de tela
    private byte[] _cells = new byte[80 * 25 * 2];
    private Bitmap? _gfx;
    private Font? _font;
    private float _fontFor;
    private bool _blink = true;
    private readonly System.Windows.Forms.Timer _blinkTimer = new() { Interval = 450 };

    public DosScreenView()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.Selectable, true);
        BackColor = Color.Black;
        for (int i = 1; i < _cells.Length; i += 2) _cells[i] = 0x07;
        _blinkTimer.Tick += (_, _) => { _blink = !_blink; if (_mode != 0x13) Invalidate(CursorRect()); };
        _blinkTimer.Start();
        Disposed += (_, _) => { _blinkTimer.Dispose(); _gfx?.Dispose(); _font?.Dispose(); };
    }

    /// <summary>Fonte de mapa de bits 8x16 (256 glifos, 4096 bytes); null volta para a fonte de tela.</summary>
    public void SetFont(byte[]? font)
    {
        _font16 = font is { Length: 4096 } ? font : null;
        Invalidate();
    }

    public bool BitmapFont => _font16 != null;

    /// <summary>X6: tecla de hardware (scancode do conjunto 1, apertada/solta, estendida com E0h).</summary>
    public event Action<int, bool, bool>? HardwareKey;

    /// <summary>Scancode e estado de WM_KEYDOWN/WM_KEYUP (e as SYS): chegam antes do ProcessCmdKey.</summary>
    public override bool PreProcessMessage(ref Message msg)
    {
        if (msg.Msg is 0x100 or 0x101 or 0x104 or 0x105)
        {
            long lp = msg.LParam.ToInt64();
            int scan = (int)((lp >> 16) & 0xFF);
            bool ext = ((lp >> 24) & 1) != 0, down = msg.Msg is 0x100 or 0x104;
            if (scan is > 0 and < 0x80) HardwareKey?.Invoke(scan, down, ext);
        }
        return base.PreProcessMessage(ref msg);
    }

    /// <summary>Tela de texto desenhada com a fonte 8x16 (8 pixels por coluna, 16 por linha), como o VGA.</summary>
    public static Bitmap RenderText(byte[] cells, int cols, int rows, byte[] font, int curRow, int curCol, bool cursor)
    {
        int w = cols * 8, h = rows * 16;
        var bmp = new Bitmap(w, h, PixelFormat.Format32bppRgb);
        var argb = Cga.Select(c => c.ToArgb()).ToArray();
        var px = new int[w * h];
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < cols; c++)
            {
                int k = (r * cols + c) * 2;
                if (k + 1 >= cells.Length) break;
                int ch = cells[k], attr = cells[k + 1];
                int fg = argb[attr & 0x0F], bg = argb[(attr >> 4) & 0x0F];
                for (int y = 0; y < 16; y++)
                {
                    int bits = font[ch * 16 + y];
                    if (cursor && r == curRow && c == curCol && y >= 14) bits = 0xFF;
                    int o = (r * 16 + y) * w + c * 8;
                    for (int x = 0; x < 8; x++) px[o + x] = (bits & (0x80 >> x)) != 0 ? fg : bg;
                }
            }
        var data = bmp.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format32bppRgb);
        try
        {
            for (int y = 0; y < h; y++) Marshal.Copy(px, y * w, data.Scan0 + y * data.Stride, w);
        }
        finally { bmp.UnlockBits(data); }
        return bmp;
    }

    public int Mode => _mode;
    public int Columns => _cols;
    public int Rows => _rows;

    /// <summary>Texto de uma linha da tela (CP437 convertido), como o usuario ve.</summary>
    public string RowText(int row)
    {
        var chars = new char[_cols];
        for (int c = 0; c < _cols; c++) chars[c] = Cp437[_cells[(row * _cols + c) * 2]];
        return new string(chars).TrimEnd();
    }

    public void SetText(int mode, int cols, int rows, byte[] cells, int curRow, int curCol)
    {
        _mode = mode;
        _cols = Math.Max(1, cols);
        _rows = Math.Max(1, rows);
        _cells = cells.Length >= _cols * _rows * 2 ? cells : new byte[_cols * _rows * 2];
        _curRow = curRow;
        _curCol = curCol;
        Invalidate();
    }

    public void SetGraphics(byte[] pixels, IReadOnlyList<(int R, int G, int B)> palette)
    {
        _mode = 0x13;
        var old = _gfx;
        _gfx = Mode13(pixels, palette);
        old?.Dispose();
        Invalidate();
    }

    /// <summary>Bitmap 320x200 do modo 13h; a paleta do DAC tem 6 bits por componente (0..63).</summary>
    public static Bitmap Mode13(byte[] pixels, IReadOnlyList<(int R, int G, int B)> palette)
    {
        var argb = new int[256];
        for (int i = 0; i < 256; i++)
        {
            var (r, g, b) = i < palette.Count ? palette[i] : (0, 0, 0);
            argb[i] = unchecked((int)0xFF000000) | (Six(r) << 16) | (Six(g) << 8) | Six(b);
        }
        var bmp = new Bitmap(320, 200, PixelFormat.Format32bppRgb);
        var data = bmp.LockBits(new Rectangle(0, 0, 320, 200), ImageLockMode.WriteOnly, PixelFormat.Format32bppRgb);
        try
        {
            var row = new int[320];
            for (int y = 0; y < 200; y++)
            {
                for (int x = 0; x < 320; x++)
                {
                    int k = y * 320 + x;
                    row[x] = argb[k < pixels.Length ? pixels[k] : 0];
                }
                Marshal.Copy(row, 0, data.Scan0 + y * data.Stride, 320);
            }
        }
        finally { bmp.UnlockBits(data); }
        return bmp;
    }

    private static int Six(int v) => Math.Clamp(v, 0, 63) * 255 / 63;

    /// <summary>Area da tela (proporcao 4:3 de um monitor CRT) centrada no controle.</summary>
    private Rectangle ScreenRect()
    {
        int w = Width, h = Height;
        if (w * 3 > h * 4) w = h * 4 / 3; else h = w * 3 / 4;
        return new Rectangle((Width - w) / 2, (Height - h) / 2, w, h);
    }

    private Rectangle CursorRect()
    {
        var s = ScreenRect();
        float cw = s.Width / (float)_cols, ch = s.Height / (float)_rows;
        return Rectangle.Inflate(new Rectangle((int)(s.X + _curCol * cw), (int)(s.Y + _curRow * ch), (int)cw + 1, (int)ch + 1), 1, 1);
    }

    protected override void OnResize(EventArgs e)
    {
        base.OnResize(e);
        Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Color.Black);
        var s = ScreenRect();
        if (_mode == 0x13)
        {
            if (_gfx == null) return;
            g.InterpolationMode = InterpolationMode.NearestNeighbor;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            g.DrawImage(_gfx, s);
            return;
        }
        if (_font16 != null)
        {
            bool cur = _blink && Focused && _curRow < _rows && _curCol < _cols;
            using var text = RenderText(_cells, _cols, _rows, _font16, _curRow, _curCol, cur);
            g.InterpolationMode = InterpolationMode.NearestNeighbor;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            g.DrawImage(text, s);
            return;
        }
        float cw = s.Width / (float)_cols, ch = s.Height / (float)_rows;
        if (_font == null || Math.Abs(_fontFor - ch) > 0.5f)
        {
            _font?.Dispose();
            // fonte do tamanho da celula: a altura manda; a largura do glifo cabe em 80 colunas com folga
            float px = ch * 0.78f;
            using (var probe = new Font(Theme.MonoFamily, px, GraphicsUnit.Pixel))
            {
                float gw = TextRenderer.MeasureText("M", probe, Size.Empty, TextFormatFlags.NoPadding).Width;
                if (gw > cw) px *= cw / gw;
            }
            _font = new Font(Theme.MonoFamily, Math.Max(4f, px), GraphicsUnit.Pixel);
            _fontFor = ch;
        }
        for (int r = 0; r < _rows; r++)
        {
            int y0 = (int)(s.Y + r * ch), y1 = (int)(s.Y + (r + 1) * ch);
            for (int c = 0; c < _cols; c++)
            {
                int k = (r * _cols + c) * 2;
                byte chr = _cells[k], attr = _cells[k + 1];
                int x0 = (int)(s.X + c * cw), x1 = (int)(s.X + (c + 1) * cw);
                var cell = new Rectangle(x0, y0, x1 - x0, y1 - y0);
                var bg = Cga[(attr >> 4) & 0x0F];    // bit 7 = fundo claro (sem piscar)
                if (bg.ToArgb() != Color.Black.ToArgb())
                    using (var b = new SolidBrush(bg)) g.FillRectangle(b, cell);
                if (chr is 0 or 0x20 or 0xFF) continue;
                char glyph = Cp437[chr];
                if (glyph == '█') { using var b = new SolidBrush(Cga[attr & 0x0F]); g.FillRectangle(b, cell); continue; }
                TextRenderer.DrawText(g, glyph.ToString(), _font, cell, Cga[attr & 0x0F],
                    TextFormatFlags.NoPadding | TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPrefix);
            }
        }
        if (_blink && _curRow < _rows && _curCol < _cols && Focused)
        {
            int k = (_curRow * _cols + _curCol) * 2 + 1;
            var color = Cga[_cells[k] & 0x0F];
            float cy = s.Y + (_curRow + 1) * ch;
            using var b = new SolidBrush(color);
            g.FillRectangle(b, s.X + _curCol * cw, cy - Math.Max(2, ch / 8), cw, Math.Max(2, ch / 8));
        }
    }

    protected override void OnGotFocus(EventArgs e) { base.OnGotFocus(e); Invalidate(); }
    protected override void OnLostFocus(EventArgs e) { base.OnLostFocus(e); Invalidate(); }
    protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); Focus(); }

    /// <summary>Tecla especial do PC (nome do protocolo dos_key) ou null para as que viram texto.</summary>
    public static string? KeyName(Keys k) => (k & Keys.KeyCode) switch
    {
        Keys.Up => "up", Keys.Down => "down", Keys.Left => "left", Keys.Right => "right",
        Keys.Home => "home", Keys.End => "end", Keys.PageUp => "pgup", Keys.PageDown => "pgdn",
        Keys.Insert => "ins", Keys.Delete => "del", Keys.Escape => "esc", Keys.Enter => "enter",
        Keys.Back => "backspace", Keys.Tab => "tab",
        Keys.F1 => "f1", Keys.F2 => "f2", Keys.F3 => "f3", Keys.F4 => "f4", Keys.F5 => "f5",
        Keys.F6 => "f6", Keys.F7 => "f7", Keys.F8 => "f8", Keys.F9 => "f9", Keys.F10 => "f10",
        _ => null,
    };
}

/// <summary>Janela "Tela DOS": a tela do programa e o teclado dele (o que for digitado aqui vai para o
/// emulador pelo dos_key). Fica sobre a janela principal (owned) e sobrevive entre execucoes.</summary>
public sealed class DosScreenForm : Form
{
    private readonly DosScreenView _view = new() { Dock = DockStyle.Fill };
    private readonly Label _status = new() { Dock = DockStyle.Bottom, Height = Theme.S(24), ForeColor = Theme.Mut, Font = Theme.UiSmall, BackColor = Theme.Panel, TextAlign = ContentAlignment.MiddleLeft, Padding = new Padding(Theme.S(8), 0, 0, 0) };
    private readonly Func<string?, string?, Task> _send;
    private readonly Func<int, bool, bool, Task>? _sendHw;
    private readonly Func<int, Task>? _setSpeed;
    private readonly FlowLayoutPanel _bar = new() { Dock = DockStyle.Top, Height = Theme.S(34), BackColor = Theme.Panel, WrapContents = false, Padding = new Padding(Theme.S(4), Theme.S(2), 0, 0) };
    private readonly Dictionary<int, NeonButton> _speedButtons = [];
    private readonly NeonButton _sound = new("♪", "Som");
    private readonly HashSet<(int, bool)> _held = [];
    private PcSpeaker? _speaker;
    private int _speakerFreq;
    private string _program = "", _state = "";
    private bool _waiting;

    /// <summary>Velocidades oferecidas (% de um 8086 de 4,77 MHz; 0 = a maxima do emulador).</summary>
    public static readonly int[] Speeds = [0, 200, 100, 50, 25, 10];

    /// <param name="send">(texto, tecla especial) -> dos_key no servidor</param>
    /// <param name="sendHw">(scancode, apertada, estendida) -> dos_keyevent (porta 60h/INT 9)</param>
    /// <param name="setSpeed">velocidade em % (0 = maxima) -> dos_speed</param>
    public DosScreenForm(Func<string?, string?, Task> send, Func<int, bool, bool, Task>? sendHw = null, Func<int, Task>? setSpeed = null)
    {
        _send = send;
        _sendHw = sendHw;
        _setSpeed = setSpeed;
        Text = "asmdbg — Tela DOS";
        BackColor = Color.Black;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        StartPosition = FormStartPosition.Manual;
        var area = Screen.PrimaryScreen?.WorkingArea ?? new Rectangle(0, 0, 1600, 1000);
        ClientSize = new Size(Theme.S(720), Theme.S(540) + Theme.S(24) + Theme.S(34));
        Location = new Point(area.Right - Width - Theme.S(24), area.Top + Theme.S(80));
        using (var ico = typeof(MainForm).Assembly.GetManifestResourceStream("asmdbg.ico"))
            if (ico != null) Icon = new Icon(ico);
        HandleCreated += (_, _) => Theme.DarkTitleBar(this);
        Controls.Add(_view);
        Controls.Add(_bar);
        Controls.Add(_status);
        _bar.Controls.Add(new Label { Text = "Velocidade", AutoSize = true, ForeColor = Theme.Mut, Font = Theme.UiSmall, Margin = new Padding(Theme.S(4), Theme.S(8), Theme.S(2), 0) });
        foreach (int pct in Speeds)
        {
            var b = new NeonButton("", pct == 0 ? "Máx" : $"{pct}%");
            int v = pct;
            b.Click += async (_, _) => await SetSpeed(v);
            _speedButtons[pct] = b;
            _bar.Controls.Add(b);
        }
        _sound.Margin = new Padding(Theme.S(14), Theme.S(3), Theme.S(3), Theme.S(3));
        _sound.Click += (_, _) => { Theme.DosSound = !Theme.DosSound; UpdateSound(); };
        _bar.Controls.Add(_sound);
        MarkSpeed(Theme.DosSpeed);
        UpdateSound();
        _view.HardwareKey += (scan, down, ext) =>
        {
            if (down) _held.Add((scan, ext)); else _held.Remove((scan, ext));
            if (_sendHw != null) _ = SendHw(scan, down, ext);
        };
        Deactivate += (_, _) => ReleaseHeld();
        FormClosed += (_, _) => { ReleaseHeld(); _speaker?.Dispose(); _speaker = null; };
        _view.KeyPress += (_, e) =>
        {
            e.Handled = true;
            if (e.KeyChar >= ' ' && e.KeyChar != (char)127) _ = Send(e.KeyChar.ToString(), null);
        };
        Shown += (_, _) => _view.Focus();
        Activated += (_, _) => _view.Focus();
        UpdateStatus();
    }

    public DosScreenView View => _view;
    public string StatusText => _status.Text;

    /// <summary>Teclas especiais (setas, Tab, Enter, F1…) chegam aqui antes da navegacao do WinForms.</summary>
    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if ((keyData & (Keys.Control | Keys.Alt)) == 0 && DosScreenView.KeyName(keyData) is { } name)
        {
            _ = Send(null, name);
            return true;
        }
        return base.ProcessCmdKey(ref msg, keyData);
    }

    private async Task SendHw(int scan, bool down, bool ext)
    {
        try { await _sendHw!(scan, down, ext); }
        catch (Exception) { /* sem programa rodando: a tecla de hardware nao tem destino */ }
    }

    /// <summary>Janela perdeu o foco com teclas apertadas: solta todas (o jogo nao fica com tecla presa).</summary>
    private void ReleaseHeld()
    {
        foreach (var (scan, ext) in _held.ToList())
            if (_sendHw != null) _ = SendHw(scan, false, ext);
        _held.Clear();
    }

    public async Task SetSpeed(int pct)
    {
        Theme.DosSpeed = pct;
        MarkSpeed(pct);
        if (_setSpeed != null)
        {
            try { await _setSpeed(pct); }
            catch (Exception ex) { _state = ex.Message; UpdateStatus(); }
        }
    }

    private void MarkSpeed(int pct)
    {
        foreach (var (v, b) in _speedButtons) b.Active = v == pct;
        UpdateStatus();
    }

    public int Speed => Theme.DosSpeed;

    private void UpdateSound()
    {
        _sound.Active = Theme.DosSound;
        if (_speaker != null) _speaker.Frequency = Theme.DosSound ? _speakerFreq : 0;
        else if (Theme.DosSound && _speakerFreq != 0) SetSpeaker(_speakerFreq);
    }

    /// <summary>Frequencia do alto-falante do PC (evento dos_speaker); 0 = mudo.</summary>
    public void SetSpeaker(int freq)
    {
        _speakerFreq = freq;
        if (!Theme.DosSound) return;
        if (_speaker == null && freq == 0) return;
        _speaker ??= new PcSpeaker();
        _speaker.Frequency = freq;
    }

    public int SpeakerFrequency => _speakerFreq;

    private async Task Send(string? text, string? key)
    {
        try { await _send(text, key); }
        catch (Exception ex) { _state = ex.Message; UpdateStatus(); }
    }

    public void SetProgram(string program, string state)
    {
        _program = program;
        _state = state;
        Text = $"asmdbg — Tela DOS · {program}";
        UpdateStatus();
    }

    public void SetState(string state)
    {
        _state = state;
        UpdateStatus();
    }

    /// <summary>Resposta do comando dos_screen do servidor.</summary>
    public void Apply(System.Text.Json.Nodes.JsonObject res)
    {
        int mode = res["mode"]?.GetValue<int>() ?? 3;
        var cur = res["cursor"]?.AsArray();
        _waiting = res["waiting_input"]?.GetValue<bool>() == true;
        if (mode == 0x13)
        {
            if (res["pixels"] is { } px)
            {
                var pal = (res["palette"]?.AsArray() ?? []).Select(c => (c![0]!.GetValue<int>(), c[1]!.GetValue<int>(), c[2]!.GetValue<int>())).ToList();
                _view.SetGraphics(Convert.FromBase64String(px.GetValue<string>()), pal);
            }
        }
        else if (res["cells"] is { } cells)
        {
            _view.SetText(mode, res["cols"]?.GetValue<int>() ?? 80, res["rows"]?.GetValue<int>() ?? 25,
                Convert.FromBase64String(cells.GetValue<string>()), cur?[0]?.GetValue<int>() ?? 0, cur?[1]?.GetValue<int>() ?? 0);
        }
        UpdateStatus();
    }

    private void UpdateStatus()
    {
        string mode = _view.Mode == 0x13 ? "modo 13h · 320×200 · 256 cores" : $"modo {_view.Mode:X2}h · texto {_view.Columns}×{_view.Rows}";
        string wait = _waiting ? " · esperando tecla (digite aqui)" : "";
        string speed = Theme.DosSpeed == 0 ? "velocidade máxima" : $"velocidade {Theme.DosSpeed}%";
        _status.Text = $"  {_state}{wait}   ·   {mode}   ·   {speed}";
        _status.ForeColor = _waiting ? Theme.Acc2 : Theme.Mut;
    }
}
