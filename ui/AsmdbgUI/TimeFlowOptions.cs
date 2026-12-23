using System.ComponentModel;
using System.Globalization;

namespace AsmdbgUI;

/// <summary>Opcoes do \"◉ Gravar\" de um projeto x86-64, lembradas por projeto: o marcador de frame (arquivo e linha;
/// nenhum = so tempo), a taxa de captura da janela (30, 60 ou 0 = sem tela) e o tamanho total do anel.</summary>
public sealed class TimeFlowRecordOptions
{
    public string? FrameFile { get; set; }
    public int FrameLine { get; set; }
    public bool NoFrame { get; set; }
    public int Screen { get; set; } = 30;
    public int RingMb { get; set; } = 256;

    public bool HasFrame => !NoFrame && FrameFile != null && FrameLine > 0;
}

/// <summary>MB/s de cada fluxo da gravacao (blocos + diario, tela a 30/s e a 60/s) e se cada um foi medido na ultima
/// gravacao do projeto (flow_x64_rates) ou e o padrao.</summary>
public sealed record TimeFlowRates(double Ring, double Screen30, double Screen60, bool RingMeasured = false, bool Screen30Measured = false,
    bool Screen60Measured = false)
{
    /// <summary>Padrao sem medicao do projeto: blocos + diario de um jogo SDL sendo jogado (o maior medido) e as capturas
    /// comprimidas a 30 e a 60 por segundo (docs/timeflow/MEDICAO2.md). O mesmo do nucleo (server/timeflow_rates.c).</summary>
    public static readonly TimeFlowRates Default = new(1.9, 1.08, 2.16);

    public static TimeFlowRates FromJson(System.Text.Json.Nodes.JsonObject o)
    {
        (double, bool) Read(string key) => o[key] is System.Text.Json.Nodes.JsonObject s
            ? (s["mb_s"]?.GetValue<double>() ?? 0, s["measured"]?.GetValue<bool>() == true) : (0, false);
        var (r, rm) = Read("ring");
        var (s30, m30) = Read("screen_30");
        var (s60, m60) = Read("screen_60");
        return r > 0 && s30 > 0 && s60 > 0 ? new(r, s30, s60, rm, m30, m60) : Default;
    }
}

/// <summary>Janela das opcoes do Gravar (mockup \"antes\", etapa 1).</summary>
public sealed class TimeFlowOptionsDialog : Form
{
    public static readonly int[] RingSizes = [128, 256, 512, 1024];
    public const string FrameInfo = "O TimeFlow conta frames pelas passagens por uma linha do programa (o marcador) e liga a elas as capturas da janela; "
        + "Pausar e revisar espera o programa nessa linha. O sugerido é um laço do código que volta ao início chamando uma função que mostra o frame "
        + "(ou o laço mais externo com chamadas). \"Nenhum\" = só tempo: sem tela e sem pausar no meio: a gravação abre ao Parar ou quando o programa termina.";
    public const string ScreenInfo = "Captura da janela de fora do processo (PrintWindow), independente do fps do programa; cada captura fica ligada ao frame em que foi feita. "
        + "Programa de console: sem janela, o TimeFlow mostra os dados (o diário de escritas em volta de cada ponto).";
    public const string RingInfo = "Gravação contínua desde o início: o mais antigo é descartado quando enche. O tamanho vale para tudo o que é guardado (blocos, escritas e capturas).";

    private readonly TimeFlowRecordOptions _opt;
    private readonly TimeFlowRates _rates;
    private readonly (string File, int Line, string Label, string? Shows)? _suggested;
    private readonly (string File, int Line)? _cursor;
    private readonly NeonButton _useSuggested = new("⧗", "Sugerido"), _useCursor = new("↦", "Linha do cursor"), _none = new("∅", "Nenhum");
    private readonly NeonButton _s30 = new("", "30/s"), _s60 = new("", "60/s"), _s0 = new("", "sem tela");
    private readonly NeonButton[] _rings;
    private readonly NeonButton _ok = new("◉", "Gravar  F6"), _cancel = new("", "Cancelar");
    private readonly Label _frameText = new() { AutoSize = false }, _frameNote = new() { AutoSize = false }, _estimate = new() { AutoSize = false };
    private readonly Label _screenNote = new() { AutoSize = false, Text = ScreenInfo }, _ringNote = new() { AutoSize = false, Text = RingInfo };

    public TimeFlowOptionsDialog(TimeFlowRecordOptions current, (string File, int Line, string Label, string? Shows)? suggested, (string File, int Line)? cursor,
        TimeFlowRates? rates = null)
    {
        _rates = rates ?? TimeFlowRates.Default;
        _opt = new TimeFlowRecordOptions
        {
            FrameFile = current.FrameFile, FrameLine = current.FrameLine, NoFrame = current.NoFrame,
            Screen = current.Screen, RingMb = current.RingMb,
        };
        _suggested = suggested;
        _cursor = cursor;
        if (!_opt.NoFrame && _opt.FrameFile == null && suggested is { } s) { _opt.FrameFile = s.File; _opt.FrameLine = s.Line; }
        Text = "Gravar com o TimeFlow";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(620), Theme.S(470));
        _rings = RingSizes.Select(mb => new NeonButton("", mb >= 1024 ? $"{mb / 1024} GB" : $"{mb} MB")).ToArray();
        foreach (var l in new[] { _frameNote, _screenNote, _ringNote, _estimate }) { l.Font = Theme.UiSmall; l.ForeColor = Theme.Mut; }
        _frameText.Font = Theme.Data;
        _frameText.ForeColor = Theme.Ink;
        _estimate.ForeColor = Theme.Acc2;
        Controls.AddRange([_frameText, _frameNote, _useSuggested, _useCursor, _none, _s30, _s60, _s0, _screenNote, _ringNote, _estimate, _ok, _cancel]);
        Controls.AddRange(_rings);
        _useSuggested.Enabled = suggested != null;
        _useCursor.Enabled = cursor != null;
        _useSuggested.Click += (_, _) => { if (_suggested is { } x) { _opt.FrameFile = x.File; _opt.FrameLine = x.Line; _opt.NoFrame = false; } Refresh2(); };
        _useCursor.Click += (_, _) => { if (_cursor is { } c) { _opt.FrameFile = c.File; _opt.FrameLine = c.Line; _opt.NoFrame = false; } Refresh2(); };
        _none.Click += (_, _) => { _opt.NoFrame = true; Refresh2(); };
        _s30.Click += (_, _) => { _opt.Screen = 30; Refresh2(); };
        _s60.Click += (_, _) => { _opt.Screen = 60; Refresh2(); };
        _s0.Click += (_, _) => { _opt.Screen = 0; Refresh2(); };
        for (int i = 0; i < _rings.Length; i++)
        {
            int mb = RingSizes[i];
            _rings[i].Click += (_, _) => { _opt.RingMb = mb; Refresh2(); };
        }
        _ok.Click += (_, _) => { DialogResult = DialogResult.OK; Close(); };
        _cancel.Click += (_, _) => { DialogResult = DialogResult.Cancel; Close(); };
        HandleCreated += (_, _) => Theme.DarkTitleBar(this);
        Refresh2();
    }

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public TimeFlowRecordOptions Options => _opt;
    public string FrameText => _frameText.Text;
    public string EstimateText => _estimate.Text;
    public void ChooseSuggested() => _useSuggested.PerformClick2();
    public void ChooseCursor() => _useCursor.PerformClick2();
    public void ChooseNone() => _none.PerformClick2();
    public void ChooseScreen(int rate) => (rate == 30 ? _s30 : rate == 60 ? _s60 : _s0).PerformClick2();
    public void ChooseRing(int mb) => _rings[Array.IndexOf(RingSizes, mb)].PerformClick2();

    /// <summary>\"≈ X MB/s → o anel de N guarda os ultimos ~T\" (todas as correntes somadas), com as taxas medidas na ultima
    /// gravacao do projeto ou, sem ela, as padrao (e o texto diz qual).</summary>
    public static string Estimate(int ringMb, int screen, TimeFlowRates? rates = null)
    {
        var r = rates ?? TimeFlowRates.Default;
        var pt = CultureInfo.GetCultureInfo("pt-BR");
        double rate = r.Ring + (screen == 30 ? r.Screen30 : screen == 60 ? r.Screen60 : 0);
        double secs = ringMb / rate;
        string held = secs >= 90 ? $"{(secs / 60).ToString("0.0", pt)} min" : $"{secs.ToString("0", pt)} s";
        string ring = ringMb >= 1024 ? $"{ringMb / 1024} GB" : $"{ringMb} MB";
        bool screenMeasured = screen == 0 || (screen == 30 ? r.Screen30Measured : r.Screen60Measured);
        string source = r.RingMeasured && screenMeasured ? "medido na última gravação deste projeto"
            : r.RingMeasured ? "blocos e escritas medidos na última gravação deste projeto; tela estimada de um jogo SDL"
            : "estimado de um jogo SDL a 144 fps; a primeira gravação deste projeto mede o dele";
        return $"≈ {rate.ToString("0.00", pt)} MB/s → o anel de {ring} guarda os últimos ~{held} ({source})";
    }

    private void Refresh2()
    {
        bool frame = _opt.HasFrame;
        if (frame)
        {
            bool isSuggested = _suggested is { } s && string.Equals(s.File, _opt.FrameFile, StringComparison.OrdinalIgnoreCase) && s.Line == _opt.FrameLine;
            string label = isSuggested && _suggested is { } x ? " " + AtLabel(x.Label) : "";
            _frameText.Text = $"{Path.GetFileName(_opt.FrameFile)}:{_opt.FrameLine}{label}" + (isSuggested ? "  (sugerido)" : "");
            _frameNote.Text = isSuggested && _suggested is { } y
                ? (y.Shows != null ? $"Laço que chama {y.Shows} e volta ao início (análise estática)." : "Laço mais externo com chamadas (nenhum laço chama uma função que mostra o frame).")
                  + " Troque pela linha do cursor no editor, ou \"nenhum\" (só tempo)."
                : "Linha escolhida no editor. \"Sugerido\" volta à proposta da análise; \"nenhum\" = só tempo.";
        }
        else
        {
            _frameText.Text = "nenhum (só tempo)";
            _frameNote.Text = _suggested == null && !_opt.NoFrame
                ? "A análise não achou um laço com chamadas: escolha uma linha no editor (Linha do cursor) ou grave só no tempo."
                : "Sem marcador: sem tela e sem pausar no meio; a gravação abre ao Parar ou quando o programa termina.";
        }
        _useSuggested.Active = frame && _suggested is { } a && string.Equals(a.File, _opt.FrameFile, StringComparison.OrdinalIgnoreCase) && a.Line == _opt.FrameLine;
        _useCursor.Active = frame && !_useSuggested.Active;
        _none.Active = !frame;
        foreach (var b in new[] { _s30, _s60, _s0 }) b.Enabled = frame || b == _s0;
        int screen = frame ? _opt.Screen : 0;
        _s30.Active = screen == 30;
        _s60.Active = screen == 60;
        _s0.Active = screen == 0;
        for (int i = 0; i < _rings.Length; i++) _rings[i].Active = RingSizes[i] == _opt.RingMb;
        _estimate.Text = Estimate(_opt.RingMb, screen, _rates);
        PerformLayout();
    }

    private static string AtLabel(string label) => label.Contains('.') ? label[label.IndexOf('.')..] : label;

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_rings == null) return;
        int x0 = Theme.S(20), w = ClientSize.Width - 2 * x0, y = Theme.S(16) + Theme.S(26);
        _frameText.Bounds = new Rectangle(x0, y, w, Theme.S(22));
        y += Theme.S(26);
        int bx = x0;
        foreach (var b in new[] { _useSuggested, _useCursor, _none }) { b.Location = new Point(bx, y); bx = b.Right + Theme.S(8); }
        y += _none.Height + Theme.S(6);
        _frameNote.Bounds = new Rectangle(x0, y, w, Theme.S(36));
        y += Theme.S(44) + Theme.S(26);
        bx = x0;
        foreach (var b in new[] { _s30, _s60, _s0 }) { b.Location = new Point(bx, y); bx = b.Right + Theme.S(8); }
        y += _s0.Height + Theme.S(6);
        _screenNote.Bounds = new Rectangle(x0, y, w, Theme.S(36));
        y += Theme.S(44) + Theme.S(26);
        bx = x0;
        foreach (var b in _rings) { b.Location = new Point(bx, y); bx = b.Right + Theme.S(8); }
        y += _rings[0].Height + Theme.S(6);
        _ringNote.Bounds = new Rectangle(x0, y, w, Theme.S(36));
        y += Theme.S(40);
        _estimate.Bounds = new Rectangle(x0, y, w, Theme.S(36));
        int by = ClientSize.Height - Theme.S(16) - _ok.Height;
        _ok.Location = new Point(ClientSize.Width - x0 - _ok.Width, by);
        _cancel.Location = new Point(_ok.Left - Theme.S(8) - _cancel.Width, by);
        Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        base.OnPaint(e);
        int x0 = Theme.S(20);
        void Head(string t, Control below) => Theme.Spaced(e.Graphics, t, Theme.TitleSmall, Theme.Acc2, x0, below.Top - Theme.S(24), 0.14);
        Head("MARCADOR DE FRAME", _frameText);
        Head("TELA", _s30);
        Head("ANEL", _rings[0]);
    }
}

internal static class NeonButtonClick
{
    /// <summary>Dispara o Click de um NeonButton (para os testes e os atalhos da janela).</summary>
    public static void PerformClick2(this NeonButton b)
    {
        if (!b.Enabled) return;
        typeof(Control).GetMethod("OnClick", System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic)!.Invoke(b, [EventArgs.Empty]);
    }
}
