using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>E6: recolher blocos. asm: funcao (label global ate o proximo label global), %macro/%endmacro,
/// struc/endstruc, section ate a proxima; C e parecidas: blocos entre chaves; Python, YAML...: pela indentacao. As linhas recolhidas somem da tela
/// (linha visual != linha do arquivo); o cursor que cai numa linha escondida abre o bloco.</summary>
public sealed partial class CodeView
{
    private static readonly Regex AsmGlobalLabel = new(@"^\s*([A-Za-z_?][\w$#@~?]*)\s*:(?!\s*equ\b)", RegexOptions.IgnoreCase);
    private static readonly Regex AsmSection = new(@"^\s*(section|segment)\b", RegexOptions.IgnoreCase);
    private static readonly Regex AsmOpen = new(@"^\s*(%i?macro|struc)\b", RegexOptions.IgnoreCase);
    private static readonly Regex AsmClose = new(@"^\s*(%endmacro|endstruc)\b", RegexOptions.IgnoreCase);

    private readonly HashSet<int> _folded = [];                 // linha (0-based) que abre o bloco recolhido
    private List<(int Start, int End)> _foldRegions = [];        // 0-based, End inclusivo
    private int[] _rowToLine = [];
    private int[] _lineToRow = [];
    private int[] _states = [];                                  // estado da sintaxe no comeco de cada linha (menos asm)

    /// <summary>Blocos que podem ser recolhidos (linhas 1-based).</summary>
    public IReadOnlyList<(int Start, int End)> FoldRegions => _foldRegions.Select(r => (r.Start + 1, r.End + 1)).ToList();
    public bool IsFolded(int line) => _folded.Contains(line - 1);
    public int VisibleRowCount => _rowToLine.Length;
    public bool IsLineHidden(int line) => line >= 1 && line <= _lines.Length && Row(line - 1) >= 0 && _rowToLine[Row(line - 1)] != line - 1;

    private int Row(int line0)
    {
        if (_lineToRow.Length != _lines.Length) RebuildRows();
        return _lineToRow[Math.Clamp(line0, 0, _lines.Length - 1)];
    }

    private int LineOfRow(int row)
    {
        if (_lineToRow.Length != _lines.Length) RebuildRows();
        if (row < 0) return 0;
        return row < _rowToLine.Length ? _rowToLine[row] : _lines.Length + (row - _rowToLine.Length);
    }

    private void RecomputeFolds()
    {
        var regions = new List<(int, int)>();
        if (_isAsm)
        {
            int lastCode(int from, int to)
            {
                int e = to;
                while (e > from && (_lines[e].Trim().Length == 0 || _lines[e].TrimStart().StartsWith(';'))) e--;
                return e;
            }
            var stack = new Stack<int>();
            int? fn = null, sec = null;
            for (int i = 0; i < _lines.Length; i++)
            {
                string l = _lines[i];
                if (AsmOpen.IsMatch(l))
                {
                    // %macro/struc no nivel do arquivo encerra a funcao e a section abertas
                    if (stack.Count == 0)
                    {
                        if (fn is int f0) { int e = lastCode(f0, i - 1); if (e > f0) regions.Add((f0, e)); fn = null; }
                        if (sec is int s1) { int e = lastCode(s1, i - 1); if (e > s1) regions.Add((s1, e)); sec = null; }
                    }
                    stack.Push(i);
                }
                else if (AsmClose.IsMatch(l) && stack.Count > 0) { int s = stack.Pop(); if (i > s) regions.Add((s, i)); }
                if (stack.Count > 0) continue;
                bool isSection = AsmSection.IsMatch(l);
                var m = AsmGlobalLabel.Match(l);
                bool isLabel = m.Success && !l.TrimStart().StartsWith('.');
                if ((isLabel || isSection) && fn is int f) { int e = lastCode(f, i - 1); if (e > f) regions.Add((f, e)); fn = null; }
                if (isSection)
                {
                    if (sec is int s0) { int e = lastCode(s0, i - 1); if (e > s0) regions.Add((s0, e)); }
                    sec = i;
                }
                if (isLabel) fn = i;
            }
            if (fn is int lf) { int e = lastCode(lf, _lines.Length - 1); if (e > lf) regions.Add((lf, e)); }
            if (sec is int ls) { int e = lastCode(ls, _lines.Length - 1); if (e > ls) regions.Add((ls, e)); }
        }
        else ScanLines(regions);
        _foldRegions = regions.Distinct().OrderBy(r => r.Item1).ThenByDescending(r => r.Item2).ToList();
        var starts = _foldRegions.Select(r => r.Start).ToHashSet();
        _folded.RemoveWhere(s => !starts.Contains(s));
        RebuildRows();
    }

    /// <summary>Le o arquivo com a linguagem dele: guarda o estado de cada linha para a pintura e acha os blocos.</summary>
    private void ScanLines(List<(int, int)> regions)
    {
        _states = new int[_lines.Length];
        var tokens = new List<SyntaxToken>();
        var braces = new Stack<int>();
        var indents = new Stack<(int Line, int Indent)>();
        int state = 0, lastText = -1;
        void CloseIndents(int indent)
        {
            while (indents.Count > 0 && indents.Peek().Indent >= indent)
                if (indents.Pop().Line is var s && lastText > s) regions.Add((s, lastText));
        }
        for (int i = 0; i < _lines.Length; i++)
        {
            string l = _lines[i];
            _states[i] = state;
            if (l.Length > LongLine) continue;   // nao vale a pena: sai sem cor
            int before = state;
            tokens.Clear();
            state = Language.Lex(l, state, tokens);
            if (tokens.Count == 0) continue;
            if (Language.Fold == FoldStyle.Indent)
            {
                // continuacao de um texto ou comentario que atravessa linhas: a indentacao dela nao conta
                if (before == 0) { CloseIndents(VisualCol(l, tokens[0].Index)); indents.Push((i, VisualCol(l, tokens[0].Index))); }
                lastText = i;
            }
            if (Language.Fold != FoldStyle.Braces) continue;
            foreach (var t in tokens)
            {
                if (t.Kind != SyntaxKind.Text || t.Length != 1) continue;
                if (l[t.Index] == '{') braces.Push(i);
                else if (l[t.Index] == '}' && braces.Count > 0)
                {
                    int s = braces.Pop();
                    // bloco que abre numa linha so com '{': recolhe a partir da linha de cima (assinatura)
                    if (s > 0 && _lines[s].Trim() == "{" && _lines[s - 1].Trim().Length > 0) s--;
                    if (i > s) regions.Add((s, i));
                }
            }
        }
        CloseIndents(0);
    }

    private void RebuildRows()
    {
        var hidden = new bool[_lines.Length];
        foreach (var (s, e) in _foldRegions)
            if (_folded.Contains(s))
                for (int i = s + 1; i <= e && i < hidden.Length; i++) hidden[i] = true;
        var rows = new List<int>(_lines.Length);
        _lineToRow = new int[_lines.Length];
        for (int i = 0; i < _lines.Length; i++)
        {
            if (!hidden[i]) rows.Add(i);
            _lineToRow[i] = Math.Max(0, rows.Count - 1);
        }
        _rowToLine = [.. rows];
    }

    /// <summary>Recolhe/abre o bloco que comeca na linha (1-based). Devolve false se nao ha bloco ali.</summary>
    public bool ToggleFold(int line)
    {
        int s = line - 1;
        if (!_foldRegions.Any(r => r.Start == s)) return false;
        if (!_folded.Remove(s)) _folded.Add(s);
        AfterFoldChange();
        return true;
    }

    public void FoldAll(bool fold)
    {
        _folded.Clear();
        if (fold)
        {
            foreach (var (s, _) in _foldRegions) _folded.Add(s);
            // cursor dentro de um bloco: vai para o inicio do bloco mais externo (fica visivel)
            var outer = _foldRegions.Where(r => r.Start < _caretLine && _caretLine <= r.End).OrderBy(r => r.Start).FirstOrDefault();
            if (outer != default)
            {
                _caretLine = outer.Start;
                _caretColumn = 0;
                _selectionStart = -1;
            }
        }
        AfterFoldChange();
    }

    /// <summary>Recolhe/abre o bloco mais interno que contem o cursor (Ctrl+Shift+[ e ]).</summary>
    public void FoldAtCaret(bool fold)
    {
        var inner = _foldRegions.Where(r => r.Start <= _caretLine && _caretLine <= r.End).OrderBy(r => r.End - r.Start).ToList();
        if (fold)
        {
            var r = inner.FirstOrDefault(x => !_folded.Contains(x.Start));
            if (inner.Count == 0 || r == default) return;
            _folded.Add(r.Start);
            _caretLine = r.Start;
            _caretColumn = Math.Min(_caretColumn, _lines[r.Start].Length);
            _selectionStart = -1;
        }
        else foreach (var r in _foldRegions.Where(x => x.Start == _caretLine)) _folded.Remove(r.Start);
        AfterFoldChange();
    }

    private void AfterFoldChange()
    {
        RebuildRows();
        UpdateScroll();
        EnsureCaretVisible();
        Invalidate();
    }

    /// <summary>Abre os blocos recolhidos que escondem a linha (0-based).</summary>
    private void RevealLine(int line0)
    {
        bool changed = false;
        foreach (var (s, e) in _foldRegions)
            if (s < line0 && line0 <= e && _folded.Remove(s)) changed = true;
        if (changed) { RebuildRows(); UpdateScroll(); }
    }
}
