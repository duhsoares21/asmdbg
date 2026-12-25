using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Correcao oferecida por um server (CodeAction ou Command do LSP) para o texto `Text` do editor `View`.</summary>
public sealed record QuickFix(string Title, bool Preferred, LanguageClient Client, JsonObject Action, CodeView View, string Text);

/// <summary>Um arquivo aberto ligado ao language server: manda o texto, mostra o autocompletar, a assinatura e a dica do
/// mouse, e pede definicao, usos e correcoes.</summary>
public sealed class LanguageDocument : IDisposable
{
    /// <summary>O texto vai inteiro a cada mudanca; acima disso o arquivo fica sem server.</summary>
    private const int MaxText = 4_000_000;

    /// <summary>Item da lista: as colunas sao da linha do cursor quando a lista foi pedida.</summary>
    private sealed record Candidate(CompletionItem Item, string Filter, string Sort, int Start, int After, string Insert, int? Caret, JsonObject Source);

    private readonly LanguageServerHost _host;
    private readonly CompletionPopup _popup = new();
    private readonly SignatureTip _signature = new();
    private readonly HoverTip _hover = new();
    private readonly System.Windows.Forms.Timer _syncTimer = new() { Interval = 200 }, _completionTimer = new(), _hoverTimer = new() { Interval = 450 };
    private string _path;
    private readonly DocumentSync _main, _lint;
    private bool _disposed;

    internal LanguageDocument(CodeView view, LanguageServerHost host)
    {
        (View, _host, _path) = (view, host, view.FilePath);
        (_main, _lint) = (new DocumentSync(view, host), new DocumentSync(view, host));
        view.Controls.AddRange([_popup, _signature, _hover]);
        view.KeyInterceptor = OnKey;
        view.CharTyped += OnChar;
        view.CaretMoved += OnCaretMoved;
        view.ContentChanged += OnContentChanged;
        view.TextReplaced += OnTextReplaced;
        view.PointerMoved += OnPointer;
        view.LostFocus += OnLostFocus;
        view.Disposed += OnViewDisposed;
        _popup.Accepted += AcceptSelected;
        _hover.MouseLeave += OnHoverLeave;
        _syncTimer.Tick += (_, _) => Flush();
        _completionTimer.Tick += (_, _) => { _completionTimer.Stop(); _ = RequestCompletion(_trigger, force: false); };
        _hoverTimer.Tick += (_, _) => { _hoverTimer.Stop(); _ = ShowHover(); };
    }

    public CodeView View { get; }
    /// <summary>Server da linguagem; o de lint so da diagnosticos e correcoes.</summary>
    public LanguageClient? Client => _main.Client;
    internal IEnumerable<ServerInfo> Servers => View.FilePath.Length == 0 || View.SourceText.Length > MaxText ? [] : ServerCatalog.ServersOf(View.FilePath, View.Language, _host.Folder);
    public CompletionPopup Popup => _popup;
    public SignatureTip Signature => _signature;
    public HoverTip Hover => _hover;
    /// <summary>Atraso do autocompletar depois de digitar (os testes usam 1).</summary>
    public int CompletionDelay { get; set; } = 80;

    // ───────────────────────── texto ─────────────────────────
    private DocumentSync SyncOf(ServerInfo server) => server.Lint ? _lint : _main;
    private DocumentSync[] Syncs => [_main, _lint];

    internal LanguageClient? ClientOf(ServerInfo server) => SyncOf(server).Client;

    internal void Use(ServerInfo server, LanguageClient? client)
    {
        if (ClientOf(server) == client) return;
        if (!server.Lint) CloseAll();
        SyncOf(server).Use(client);
    }

    /// <summary>O server ficou pronto.</summary>
    internal void Open(LanguageClient client) { foreach (var s in Syncs) if (s.Client == client) s.Open(); }

    internal void PullDiagnostics(LanguageClient client) { foreach (var s in Syncs) if (s.Client == client) _ = s.Pull(); }

    private void OnContentChanged()
    {
        HideHover();
        foreach (var s in Syncs) s.Changed();
        _syncTimer.Stop();
        if (Syncs.Any(s => s.IsOpen)) _syncTimer.Start();
    }

    /// <summary>Recarregado do disco ou renomeado; com outro nome pode ser outra linguagem, e outro server.</summary>
    private void OnTextReplaced()
    {
        CloseAll();
        if (string.Equals(_path, View.FilePath, StringComparison.Ordinal)) { OnContentChanged(); return; }
        _path = View.FilePath;
        _syncTimer.Stop();
        foreach (var s in Syncs) s.Use(null);
        _host.Connect(this);
    }

    private void Flush()
    {
        _syncTimer.Stop();
        foreach (var s in Syncs) s.Flush();
    }

    internal void Saved() { _syncTimer.Stop(); foreach (var s in Syncs) s.Saved(); }

    // ───────────────────────── correcoes rapidas ─────────────────────────
    /// <summary>Correcoes que os servers oferecem para os diagnosticos escolhidos deste arquivo; as recomendadas primeiro.</summary>
    public async Task<List<QuickFix>> QuickFixes(Func<LspDiagnostic, bool> wanted)
    {
        Flush();
        var lists = await Task.WhenAll(Syncs.Select(s => QuickFixes(s, wanted)));
        return lists.SelectMany(l => l).OrderBy(f => f.Preferred ? 0 : 1).ToList();
    }

    private async Task<List<QuickFix>> QuickFixes(DocumentSync sync, Func<LspDiagnostic, bool> wanted)
    {
        // as posicoes de um texto anterior estragariam o arquivo
        if (!sync.Can("codeActionProvider") || !await sync.UpToDate() || !sync.Can("codeActionProvider")) return [];
        var client = sync.Client!;
        var found = _host.DiagnosticsFrom(client, sync.Path).Where(wanted).ToList();
        if (found.Count == 0) return [];
        var (first, last) = (found.MinBy(d => (d.Line, d.Col))!, found.MaxBy(d => (d.EndLine, d.EndCol))!);
        string text = View.SourceText;
        var result = await client.Ask("textDocument/codeAction", new JsonObject
        {
            ["textDocument"] = sync.Identifier(),
            ["range"] = new JsonObject { ["start"] = Lsp.Position(first.Line, first.Col), ["end"] = Lsp.Position(last.EndLine, last.EndCol) },
            ["context"] = new JsonObject
            {
                ["diagnostics"] = new JsonArray(found.Select(d => JsonNode.Parse(d.Raw)).ToArray()), ["only"] = new JsonArray("quickfix"), ["triggerKind"] = 1,
            },
        });
        return (result as JsonArray ?? []).OfType<JsonObject>()
            .Where(a => a["disabled"] == null && Lsp.Text(a["title"]).Length > 0 && (Lsp.Text(a["kind"]) is var kind && kind.Length == 0 || kind.StartsWith("quickfix", StringComparison.Ordinal)))
            .Select(a => new QuickFix(Lsp.Text(a["title"]), a["isPreferred"] is JsonValue v && v.TryGetValue(out bool yes) && yes, client, a, View, text)).ToList();
    }

    /// <summary>Falso se a edicao foi feita para um texto deste arquivo que nao e mais o que o server tem.</summary>
    internal bool HasVersion(LanguageClient client, int version) => Syncs.All(s => s.Client != client || s.Version == version);

    private JsonObject At(int line, int col) => new() { ["textDocument"] = _main.Identifier(), ["position"] = Lsp.Position(line, col) };
    private JsonObject AtCaret() => At(View.CaretLine - 1, View.CaretColumn);

    // ───────────────────────── definicao e usos ─────────────────────────
    public bool CanNavigate(string provider) => _main.Can(provider);

    public async Task<List<(string Path, int Line, int Col, int Length)>> Definition()
    {
        Flush();
        return Lsp.Locations(await Client!.Ask("textDocument/definition", AtCaret()));
    }

    public async Task<List<(string Path, int Line, int Col, int Length)>> References()
    {
        Flush();
        var p = AtCaret();
        p["context"] = new JsonObject { ["includeDeclaration"] = true };
        return Lsp.Locations(await Client!.Ask("textDocument/references", p));
    }

    // ───────────────────────── autocompletar ─────────────────────────
    private List<Candidate> _candidates = [];
    private List<Candidate> _shown = [];
    private int _line = -1, _asked;
    private bool _incomplete;
    private string? _trigger;
    private CancellationTokenSource? _completionCancel, _signatureCancel, _hoverCancel;

    private string BeforeCaret => View.CaretLineText[..Math.Min(View.CaretColumn, View.CaretLineText.Length)];

    private static bool IsWord(char c) => char.IsLetterOrDigit(c) || c is '_' or '$';

    private static int WordStart(string before)
    {
        int i = before.Length;
        while (i > 0 && IsWord(before[i - 1])) i--;
        return i;
    }

    private bool OnKey(Keys key)
    {
        if (key == (Keys.Control | Keys.Space)) { _ = RequestCompletion(null, force: true); return true; }
        if (key == (Keys.Control | Keys.Shift | Keys.Space)) { _ = RequestSignature(); return true; }
        if (_popup.Visible)
            switch (key)
            {
                case Keys.Down: _popup.MoveSelection(1); return true;
                case Keys.Up: _popup.MoveSelection(-1); return true;
                case Keys.PageDown: _popup.MoveSelection(CompletionPopup.MaxRows); return true;
                case Keys.PageUp: _popup.MoveSelection(-CompletionPopup.MaxRows); return true;
                case Keys.Enter:
                case Keys.Tab: AcceptSelected(); return true;
                case Keys.Escape: CloseCompletion(); return true;
            }
        if (key != Keys.Escape || !_signature.Visible && !_hover.Visible) return false;
        CloseSignature();
        HideHover();
        return true;
    }

    private void OnChar(char c)
    {
        if (!_main.IsOpen || Client == null) return;
        string text = c.ToString();
        if (IsWord(c))
        {
            // com a lista aberta, OnCaretMoved ja filtrou; lista parcial precisa ser pedida de novo
            string before = BeforeCaret;
            if (!char.IsDigit(before[Math.Min(WordStart(before), before.Length - 1)]) && (!_popup.Visible || _incomplete)) Schedule(null);
        }
        else if (Client.CompletionTriggers.Contains(text)) { CloseCompletion(); Schedule(text); }
        else CloseCompletion();
        if (_signature.Visible || Client.SignatureTriggers.Contains(text)) _ = RequestSignature(text);
    }

    private void Schedule(string? trigger)
    {
        _trigger = trigger;
        _completionTimer.Stop();
        _completionTimer.Interval = Math.Max(1, CompletionDelay);
        _completionTimer.Start();
    }

    private void OnCaretMoved()
    {
        HideHover();
        if (_popup.Visible) { if (View.CaretLine == _line) Filter(false); else CloseCompletion(); }
        if (_signature.Visible && View.CaretLine != _signatureLine) CloseSignature();
    }

    private static CancellationToken Renew(ref CancellationTokenSource? source)
    {
        source?.Cancel();
        return (source = new CancellationTokenSource()).Token;
    }

    public async Task RequestCompletion(string? trigger, bool force)
    {
        if (!CanNavigate("completionProvider")) return;
        Flush();
        var cancel = Renew(ref _completionCancel);
        int line = View.CaretLine, col = View.CaretColumn;
        string text = View.CaretLineText;
        var p = AtCaret();
        p["context"] = trigger == null ? new JsonObject { ["triggerKind"] = 1 } : new JsonObject { ["triggerKind"] = 2, ["triggerCharacter"] = trigger };
        var result = await Client!.Ask("textDocument/completion", p, cancel);
        if (cancel.IsCancellationRequested || _disposed || View.CaretLine != line || View.CaretColumn < col) return;
        _incomplete = result is JsonObject o && o["isIncomplete"] is JsonValue v && v.TryGetValue(out bool yes) && yes;
        var items = result as JsonArray ?? result?["items"] as JsonArray ?? [];
        (_line, _asked) = (line, col);
        int word = WordStart(text[..Math.Min(col, text.Length)]);
        _candidates = items.OfType<JsonObject>().Select(i => Read(i, line - 1, col, word)).OfType<Candidate>().ToList();
        Filter(force);
    }

    private static Candidate? Read(JsonObject item, int line, int col, int word)
    {
        string label = Lsp.Text(item["label"]);
        if (label.Length == 0) return null;
        var edit = Lsp.Edit(item["textEdit"]);
        // so edicao na linha do cursor e que comeca antes dele cabe na lista
        if (edit is { } e && (e.StartLine != line || e.EndLine != line || e.StartCol > col)) return null;
        string insert = edit?.Text ?? (Lsp.Text(item["insertText"]) is { Length: > 0 } t ? t : label);
        int? caret = null;
        if (Number(item["insertTextFormat"]) == 2) (insert, caret) = Lsp.PlainSnippet(insert);
        // o modulo de onde o nome viria (labelDetails) distingue dois itens de mesmo nome
        string detail = string.Join(" · ", new[] { Lsp.Text(item["detail"]).Split('\n')[0].Trim(), Lsp.Text(item["labelDetails"]?["description"]).Trim() }.Where(d => d.Length > 0).Distinct());
        string shown = (label + Lsp.Text(item["labelDetails"]?["detail"])).Trim();
        return new Candidate(new CompletionItem(shown, insert, Lsp.KindOf(item["kind"]), detail),
            Lsp.Text(item["filterText"]) is { Length: > 0 } filter ? filter : label.Trim(), Lsp.Text(item["sortText"]) is { Length: > 0 } sort ? sort : label,
            edit?.StartCol ?? word, Math.Max(0, (edit?.EndCol ?? col) - col), insert, caret, item);
    }

    /// <summary>Quao bem o texto digitado combina: 0 comeco igual, 1 comeco sem ver maiusculas, 2 no meio, 3 letras em ordem; -1 nao combina.</summary>
    public static int Match(string typed, string candidate)
    {
        if (candidate.StartsWith(typed, StringComparison.Ordinal)) return 0;
        if (candidate.StartsWith(typed, StringComparison.OrdinalIgnoreCase)) return 1;
        if (candidate.Contains(typed, StringComparison.OrdinalIgnoreCase)) return 2;
        int at = 0;
        foreach (char c in candidate) if (at < typed.Length && char.ToUpperInvariant(c) == char.ToUpperInvariant(typed[at])) at++;
        return at == typed.Length ? 3 : -1;
    }

    private void Filter(bool force)
    {
        string before = BeforeCaret;
        // apagou ate antes do ponto onde a lista foi pedida ou saiu da palavra
        if (_candidates.Count == 0 || before.Length < WordStart(View.CaretLineText[..Math.Min(_asked, View.CaretLineText.Length)])
            || before.Length > _asked && !before[_asked..].All(IsWord)) { CloseCompletion(); return; }
        _shown = _candidates.Where(c => c.Start <= before.Length).Select(c => (c, Rank: Match(before[c.Start..], c.Filter))).Where(x => x.Rank >= 0)
            .OrderBy(x => x.Rank).ThenBy(x => x.c.Sort, StringComparer.Ordinal).Select(x => x.c).ToList();
        if (_shown.Count == 0 || !force && _shown.Count == 1 && _shown[0].Insert == before[_shown[0].Start..]) { CloseCompletion(); return; }
        _popup.SetItems(_shown.Select(c => c.Item).ToList());
        _popup.ShowAt(View);
        HideHover();
    }

    private void AcceptSelected()
    {
        if (_popup.SelectedIndex < 0 || _popup.SelectedIndex >= _shown.Count) { CloseCompletion(); return; }
        var c = _shown[_popup.SelectedIndex];
        CloseCompletion();
        int line = View.CaretLine - 1, caret = View.CaretColumn;
        var extra = Extra(c.Source, line);
        View.ApplyEdits([new TextEdit(line, c.Start, line, caret + c.After, c.Insert), .. extra], main: 0, c.Caret);
        View.Focus();
        if (extra.Count == 0 && Client?.ResolvesCompletion == true) _ = ApplyResolved(c.Source, line);
    }

    /// <summary>Edicoes que acompanham o item (o import, o #include): so as que ficam antes da linha do cursor.</summary>
    private static List<TextEdit> Extra(JsonNode? item, int line) =>
        (item?["additionalTextEdits"] as JsonArray ?? []).Select(Lsp.Edit).OfType<TextEdit>().Where(e => e.EndLine < line || e.EndLine == line && e.EndCol == 0).ToList();

    private async Task ApplyResolved(JsonObject item, int line)
    {
        string text = View.SourceText;
        var resolved = await Client!.Ask("completionItem/resolve", (JsonObject)item.DeepClone());
        // se o texto ja mudou, as posicoes da resposta nao valem mais
        if (_disposed || Extra(resolved, line) is not { Count: > 0 } extra || View.SourceText != text) return;
        View.ApplyEdits(extra);
    }

    private void CloseCompletion()
    {
        _completionTimer.Stop();
        _completionCancel?.Cancel();
        _popup.Visible = false;
    }

    // ───────────────────────── assinatura ─────────────────────────
    private int _signatureLine;

    public async Task RequestSignature(string? trigger = null)
    {
        if (!CanNavigate("signatureHelpProvider")) return;
        Flush();
        var cancel = Renew(ref _signatureCancel);
        int line = View.CaretLine;
        var p = AtCaret();
        var context = new JsonObject { ["triggerKind"] = trigger == null ? 1 : 2, ["isRetrigger"] = _signature.Visible };
        if (trigger != null) context["triggerCharacter"] = trigger;
        p["context"] = context;
        var result = await Client!.Ask("textDocument/signatureHelp", p, cancel);
        if (cancel.IsCancellationRequested || _disposed || View.CaretLine != line) return;
        var signatures = (result?["signatures"] as JsonArray ?? []).OfType<JsonObject>().ToList();
        if (signatures.Count == 0) { CloseSignature(); return; }
        int active = Math.Clamp(Number(result!["activeSignature"]) ?? 0, 0, signatures.Count - 1);
        var s = signatures[active];
        string label = Lsp.Text(s["label"]).Replace("\r", "").Replace('\n', ' ');
        var names = (s["parameters"] as JsonArray ?? []).Select(x => x?["label"] is JsonArray { Count: 2 } r && Number(r[0]) is int a && Number(r[1]) is int b
            && a >= 0 && a <= b && b <= label.Length ? label[a..b] : Lsp.Text(x?["label"])).ToList();
        int current = Number(s["activeParameter"]) ?? Number(result["activeParameter"]) ?? 0;
        _signature.Set(new JsonObject { ["signature"] = label, ["params"] = new JsonArray(names.Select(n => (JsonNode?)n).ToArray()),
            ["notes"] = signatures.Count > 1 ? new JsonArray($"{active + 1} de {signatures.Count} formas") : new JsonArray() }, current);
        _signatureLine = line;
        _signature.ShowAt(View);
    }

    private static int? Number(JsonNode? n) => n is JsonValue v && v.TryGetValue(out int i) ? i : null;

    private void CloseSignature() { _signatureCancel?.Cancel(); _signature.Visible = false; }

    // ───────────────────────── dica do mouse ─────────────────────────
    private (int Line, int Col)? _pointer;
    private (int Line, int Col, int EndLine, int EndCol)? _hovered;

    private void OnPointer((int Line, int Col)? at)
    {
        if (at == null && _hover.Visible && _hover.ClientRectangle.Contains(_hover.PointToClient(Cursor.Position))) return; // passou para dentro da dica
        if (_hover.Visible && at is { } p && _hovered is { } h && Inside(p, h)) return;
        _pointer = at;
        HideHover();
        if (at != null && !_popup.Visible) _hoverTimer.Start();
    }

    private static bool Inside((int Line, int Col) p, (int Line, int Col, int EndLine, int EndCol) r) =>
        (p.Line, p.Col).CompareTo((r.Line, r.Col)) >= 0 && (p.Line, p.Col).CompareTo((r.EndLine, r.EndCol)) < 0;

    private void HideHover()
    {
        _hoverTimer.Stop();
        _hoverCancel?.Cancel();
        _hover.Visible = false;
    }

    private void OnHoverLeave(object? sender, EventArgs e) => HideHover();

    /// <summary>Diagnosticos e documentacao do ponto do texto (linha e coluna a partir de 0).</summary>
    public Task ShowHoverAt(int line, int col) { _pointer = (line, col); return ShowHover(); }

    private async Task ShowHover()
    {
        if (_pointer is not { } at) return;
        var cancel = Renew(ref _hoverCancel);
        JsonNode? result = null;
        if (CanNavigate("hoverProvider"))
        {
            Flush();
            result = await Client!.Ask("textDocument/hover", At(at.Line, at.Col), cancel);
            if (cancel.IsCancellationRequested || _disposed) return;
        }
        var here = _host.DiagnosticsOf(View.FilePath).Where(d => Inside(at, (d.Line, d.Col, d.EndLine, Math.Max(d.EndCol, d.EndLine == d.Line ? d.Col + 1 : 0)))).ToList();
        var lines = here.SelectMany(d => d.Message.Split('\n').Select((m, i) =>
            new HoverLine(i == 0 && d.Label.Length > 0 ? $"{m}  ({d.Label})" : m, false, d.Severity))).ToList();
        var help = Lsp.HoverLines(result?["contents"]);
        if (lines.Count > 0 && help.Count > 0) lines.Add(new HoverLine("", false, null));
        lines.AddRange(help.Select(h => new HoverLine(h.Text, h.Code, null)));
        if (lines.Count == 0) return;
        _hovered = Lsp.Range(result?["range"]) ?? View.WordRange(at.Line, at.Col);
        _hover.Show(View, lines, _hovered.Value.Line, _hovered.Value.Line == at.Line ? _hovered.Value.Col : at.Col);
    }

    // ───────────────────────── fim ─────────────────────────
    private void CloseAll() { CloseCompletion(); CloseSignature(); HideHover(); }
    private void OnLostFocus(object? sender, EventArgs e) { CloseCompletion(); CloseSignature(); }
    private void OnViewDisposed(object? sender, EventArgs e) => Dispose();

    public void Dispose()
    {
        if (_disposed) return;
        foreach (var s in Syncs) s.Use(null);
        CloseAll();
        _disposed = true;
        _host.Detach(this);
        foreach (var t in new[] { _syncTimer, _completionTimer, _hoverTimer }) t.Dispose();
        View.KeyInterceptor = null;
        View.CharTyped -= OnChar;
        View.CaretMoved -= OnCaretMoved;
        View.ContentChanged -= OnContentChanged;
        View.TextReplaced -= OnTextReplaced;
        View.PointerMoved -= OnPointer;
        View.LostFocus -= OnLostFocus;
        View.Disposed -= OnViewDisposed;
        foreach (var c in new Control[] { _popup, _signature, _hover }) c.Dispose();
    }
}
