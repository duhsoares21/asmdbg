using AsmdbgUI;

namespace TimeFlow;

/// <summary>Overlay da tela (FX4e, mockup v3): os valores fixados no Estado ficam numa coluna ao lado da captura, cada
/// grupo ligado por uma linha ao ponto que o usuario clicou na imagem (referencia, nao posicao: o asmdbg nao sabe quais
/// variaveis sao coordenadas). Camadas: valores fixados, mudanças (o que mudou neste frame), rastro (a serie do valor) e
/// fantasma de B (o valor de B ao lado do de A, comparando). O estado vai no .tflow e fica lembrado por programa.</summary>
public sealed partial class TimeFlowForm
{
    public const string OverlayHint = "clique na imagem para ligar um valor fixado ao objeto";
    public const string PinHereItem = "＋ Fixar outro símbolo e ligar a este ponto…";

    private readonly List<SymbolInfo> _pinned = [];
    private ViewState _view = new();
    private readonly LayerChips _chips = new() { Dock = DockStyle.Bottom, Visible = false };
    private (long Frame, long Of, long Lag, bool Has) _shotA, _shotB;

    public ViewState View => _view;
    public LayerChips Layers => _chips;
    public IReadOnlyList<SymbolInfo> Pinned => _pinned;

    private void WireOverlay()
    {
        _capture.ImageClicked += (x, y, p) => ShowOverlayMenu(_capture, x, y, p);
        _captureB.ImageClicked += (x, y, p) => ShowOverlayMenu(_captureB, x, y, p);
        _chips.Toggled += (i, on) =>
        {
            switch (i)
            {
                case 0: _view.Values = on; break;
                case 1: _view.Changes = on; break;
                case 2: _view.Trail = on; break;
                default: _view.Ghost = on; break;
            }
            SaveView();
            UpdateOverlay();
        };
    }

    /// <summary>O texto com que um simbolo fica guardado: o nome (com o tamanho quando nao e o do simbolo).</summary>
    private string SpecOf(SymbolInfo v)
    {
        if (_pinned.FirstOrDefault(p => p.Addr == v.Addr && p.Size == v.Size) is { } pin) v = pin;
        return _rec?.ParseVariable(v.Name) is { } plain && plain.Addr == v.Addr && plain.Size == v.Size ? v.Name : $"{v.Name},{v.Size}";
    }

    /// <summary>Ao abrir uma gravacao: o estado guardado no arquivo; sem ele, o lembrado para o programa; sem nenhum, vazio.</summary>
    private void LoadView()
    {
        _pinned.Clear();
        _view = ViewState.FromJson(_rec?.ViewText) ?? (_rec != null ? ViewStore.Load(_rec.Program) : null) ?? new ViewState();
        if (_rec != null)
            foreach (var spec in _view.Pinned)
                if (_rec.ParseVariable(spec) is { } v && !_pinned.Any(p => p.Addr == v.Addr && p.Size == v.Size)) _pinned.Add(v);
        if (_rec != null && !_view.IsEmpty) _rec.ViewText = _view.ToJson();
        _chips.Set(0, _view.Values);
        _chips.Set(1, _view.Changes);
        _chips.Set(2, _view.Trail);
        _chips.Set(3, _view.Ghost, enabled: false);
    }

    /// <summary>Guarda o estado da janela: na gravacao (vai no proximo Salvar…) e por programa.</summary>
    private void SaveView()
    {
        if (_rec == null) return;
        _view.Pinned = _pinned.Select(SpecOf).ToList();
        _rec.ViewText = _view.ToJson();
        ViewStore.Save(_rec.Program, _view);
    }

    /// <summary>Inicio do frame que contem o tick (o inicio da gravacao antes do primeiro frame).</summary>
    private long FrameStart(long tick)
    {
        int n = _rec!.FrameNumber(tick);
        return n > 0 ? _rec.Frames[n - 1] : _rec.BaseTick;
    }

    private static string NoteOf((long Frame, long Of, long Lag, bool Has) shot) =>
        shot.Has && shot.Lag > 0
            ? $"valores do instante exato (frame {OverlayText.Frames(shot.Frame)}); a imagem é a captura do frame {OverlayText.Frames(shot.Of)} (−{shot.Lag})"
            : "";

    /// <summary>Refaz o overlay das capturas com os valores do cursor (chamado depois de cada Show).</summary>
    private void UpdateOverlay()
    {
        bool on = _rec is { IsX64: true, Captures: > 0 } && _capture.Visible;
        _chips.Visible = on;
        if (!on)
        {
            _capture.Overlay = _captureB.Overlay = OverlayFrame.Empty;
            return;
        }
        bool pass = InPass;
        _chips.Set(3, _view.Ghost, enabled: pass);
        _chips.Hint = _view.Groups.Any(g => g.HasPoint) ? "" : OverlayHint;
        var rows = _state.Rows;
        _capture.Overlay = OverlayFrame.Build(_view, rows, r => SpecOf(r.Variable), FrameStart(TickA), TickA, false, pass && _view.Ghost, NoteOf(_shotA));
        _captureB.Overlay = pass
            ? OverlayFrame.Build(_view, rows, r => SpecOf(r.Variable), FrameStart(TickB), TickB, true, _view.Ghost, NoteOf(_shotB))
            : OverlayFrame.Empty;
    }

    /// <summary>O grupo cujo ponto esta perto do ponto clicado (relativo a imagem) na captura `view`, ou null.</summary>
    private OverlayGroup? GroupNear(CaptureView view, double x, double y)
    {
        var d = view.ImageRect;
        if (d.IsEmpty) return null;
        double best = Theme.S(14);
        OverlayGroup? near = null;
        foreach (var g in _view.Groups.Where(g => g.HasPoint))
        {
            double dx = (g.X - x) * d.Width, dy = (g.Y - y) * d.Height, dist = Math.Sqrt(dx * dx + dy * dy);
            if (dist <= best) { best = dist; near = g; }
        }
        return near;
    }

    private void ShowOverlayMenu(CaptureView view, double x, double y, Point at) => OverlayMenu(view, x, y).Show(view, at);

    /// <summary>Menu do clique na imagem: ligar um fixado (o grupo dele) a este ponto; perto de um ponto, juntar outros
    /// fixados ao grupo dele, separar membros ou remover o ponto; fixar outro simbolo e ligar aqui.</summary>
    public ContextMenuStrip OverlayMenu(CaptureView view, double x, double y)
    {
        var menu = Theme.MakeMenu();
        void Item(string text, Func<Task> act) => menu.Items.Add(new ToolStripMenuItem(text, null, (_, _) => _ = Guard(act)));
        var near = GroupNear(view, x, y);
        var specs = _pinned.Select(SpecOf).ToList();
        if (near != null)
        {
            var members = new[] { near.Name }.Concat(near.Members).ToList();
            foreach (var s in specs.Where(s => !members.Contains(s)))
                Item($"＋ Juntar {s} ao ponto de {near.Name}", () => { _view.Join(s, near); return Changed(); });
            foreach (var m in near.Members.ToList())
                Item($"− Separar {m} de {near.Name}", () => { _view.Leave(m); return Changed(); });
            Item($"✕ Remover o ponto de {near.Name}", () => { _view.RemoveGroup(near); return Changed(); });
            menu.Items.Add(new ToolStripSeparator());
        }
        foreach (var s in specs)
        {
            var g = _view.GroupOf(s);
            if (g != null && g == near) continue;
            if (g != null && g.Name != s) continue;          // membro de outro grupo: vai junto com o ponto dele
            string text = g != null && g.HasPoint ? $"↦ Mover o ponto de {s} para cá" : $"● Ligar {s} a este ponto";
            Item(text, () => { _view.SetPoint(s, x, y); return Changed(); });
        }
        Item(PinHereItem, async () =>
        {
            string? text = Prompt("Fixar e ligar a este ponto", "Símbolo ou endereço (ex.: total, total,4, 0x1234):");
            if (string.IsNullOrWhiteSpace(text)) return;
            await PinAndPoint(text, x, y);
        });
        return menu;
    }

    /// <summary>Fixa o simbolo do texto e liga o grupo dele ao ponto (relativo a imagem).</summary>
    public async Task PinAndPoint(string text, double x, double y)
    {
        if (await PinSpec(text) is not { } v) return;
        _view.SetPoint(SpecOf(v), x, y);
        await Changed();
    }

    private Task Changed()
    {
        SaveView();
        UpdateOverlay();
        return Task.CompletedTask;
    }
}
