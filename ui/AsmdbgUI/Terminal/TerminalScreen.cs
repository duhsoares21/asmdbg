using System.Text;

namespace AsmdbgUI;

/// <summary>A tela do terminal: linhas, cursor, cores em uso, historico e modos. Quem le as sequencias e chama estas
/// operacoes e o <see cref="TerminalParser"/>. Colunas e linhas contam a partir de 0.</summary>
internal sealed partial class TerminalScreen
{
    private struct SavedCursor
    {
        public int X, Y;
        public bool WrapPending, Origin;
        public TerminalCell Pen;
    }

    private TerminalLine[] _main, _alternate, _rows;
    private SavedCursor _savedMain, _savedAlternate;
    private bool[] _tabs;
    private bool _wrapPending;
    private int _top, _bottom;
    /// <summary>Cores e estilo do proximo caractere (so Fore, Back e Style).</summary>
    private TerminalCell _pen;

    public TerminalScreen(int columns, int rows, int historyLimit = 10_000)
    {
        (Columns, Rows) = (Math.Max(1, columns), Math.Max(1, rows));
        _main = NewRows();
        _alternate = NewRows();
        _rows = _main;
        _tabs = NewTabs(Columns);
        _bottom = Rows - 1;
        History = new TerminalHistory(historyLimit);
    }

    public int Columns { get; private set; }
    public int Rows { get; private set; }
    public int CursorX { get; private set; }
    public int CursorY { get; private set; }
    public TerminalHistory History { get; }
    /// <summary>Tela separada dos programas de tela cheia: nao tem historico.</summary>
    public bool IsAlternate => _rows == _alternate;

    // ── modos ligados pelos programas ──
    public bool CursorVisible { get; set; } = true;
    /// <summary>Forma pedida por DECSCUSR: 0 padrao, 1-2 bloco, 3-4 sublinhado, 5-6 barra (impar pisca).</summary>
    public int CursorShape { get; set; }
    public bool AutoWrap { get; set; } = true;
    public bool InsertMode { get; set; }
    public bool NewLineMode { get; set; }
    public bool ReverseScreen { get; set; }
    public bool ApplicationCursorKeys { get; set; }
    public bool BracketedPaste { get; set; }
    public bool FocusEvents { get; set; }
    /// <summary>O ConPTY quer as teclas inteiras (tecla, modificadores), nao so o texto delas.</summary>
    public bool Win32Input { get; set; }
    /// <summary>Eventos de mouse pedidos: 0 nenhum, 1000 cliques, 1002 cliques e arrasto, 1003 todos.</summary>
    public int MouseMode { get; set; }
    public bool MouseSgr { get; set; }
    public string Title { get; set; } = "";

    /// <summary>Linhas do historico mais as da tela.</summary>
    public int LineCount => (IsAlternate ? 0 : History.Count) + Rows;

    /// <summary>Linha contada do comeco do historico.</summary>
    public TerminalLine Line(int index)
    {
        int history = IsAlternate ? 0 : History.Count;
        return index < history ? History[index] : _rows[index - history];
    }

    public TerminalLine ScreenLine(int row) => _rows[row];

    /// <summary>Texto entre duas posicoes (a ultima coluna nao entra), com as linhas quebradas pela largura emendadas.</summary>
    public string TextBetween(int startLine, int startColumn, int endLine, int endColumn)
    {
        var text = new StringBuilder();
        for (int i = startLine; i <= endLine; i++)
        {
            var line = Line(i);
            int from = i == startLine ? startColumn : 0;
            int to = i == endLine ? endColumn : int.MaxValue;
            line.AppendText(text, from, line.Wrapped ? to : Math.Min(to, line.UsedLength));
            if (i < endLine && !line.Wrapped) text.Append("\r\n");
        }
        return text.ToString();
    }

    // ───────────── escrita ─────────────
    public void Print(int rune)
    {
        int width = CharWidth.Of(rune);
        if (width == 0) { AddMark(rune); return; }
        if (width > Columns) return;

        if (_wrapPending && AutoWrap) WrapLine();
        if (CursorX + width > Columns)
        {
            // caractere de duas colunas na ultima: vai inteiro para a linha de baixo
            if (AutoWrap)
            {
                Erase(CursorY, CursorX, Columns);
                _rows[CursorY].Cells[CursorX].Style = CellStyle.WideGap;
                WrapLine();
            }
            else CursorX = Columns - width;
        }
        if (InsertMode) InsertCells(width);

        var line = _rows[CursorY];
        SplitWide(line, CursorX);
        SplitWide(line, CursorX + width);
        var cell = _pen;
        cell.Rune = rune;
        if (width == 2)
        {
            var tail = _pen;
            tail.Style |= CellStyle.WideTail;
            line.Cells[CursorX + 1] = tail;
            cell.Style |= CellStyle.Wide;
        }
        line.Cells[CursorX] = cell;

        CursorX += width;
        if (CursorX < Columns) return;
        CursorX = Columns - 1;
        // o cursor fica na ultima coluna; a quebra so acontece se vier outro caractere
        _wrapPending = true;
        line.Wrapped = false;
    }

    private void WrapLine()
    {
        _rows[CursorY].Wrapped = true;
        CursorX = 0;
        LineFeed();
    }

    private void AddMark(int rune)
    {
        int x = _wrapPending ? CursorX : CursorX - 1;
        if (x < 0) return;
        var cells = _rows[CursorY].Cells;
        if (cells[x].Has(CellStyle.WideTail) && x > 0) x--;
        // um limite: texto com milhares de acentos no mesmo lugar nao pode crescer sem fim
        if (cells[x].Rune != 0 && (cells[x].Marks?.Length ?? 0) < 16) cells[x].Marks += char.ConvertFromUtf32(rune);
    }

    /// <summary>Se a coluna corta um caractere de duas ao meio, apaga as duas metades.</summary>
    private static void SplitWide(TerminalLine line, int x)
    {
        if (x <= 0 || x >= line.Cells.Length || !line.Cells[x].Has(CellStyle.WideTail)) return;
        line.Cells[x - 1] = new TerminalCell { Back = line.Cells[x - 1].Back };
        line.Cells[x] = new TerminalCell { Back = line.Cells[x].Back };
    }

    // ───────────── cursor ─────────────
    /// <summary>Move o cursor; em modo de origem a linha conta a partir da regiao de rolagem.</summary>
    public void MoveTo(int x, int y)
    {
        SetCursor(x, OriginMode ? Math.Clamp(y + _top, _top, _bottom) : y);
    }

    private void SetCursor(int x, int y)
    {
        CursorX = Math.Clamp(x, 0, Columns - 1);
        CursorY = Math.Clamp(y, 0, Rows - 1);
        _wrapPending = false;
    }

    public void MoveToColumn(int x) => SetCursor(x, CursorY);
    public void MoveToRow(int y) => MoveTo(CursorX, y);
    public void MoveColumns(int count) => SetCursor(CursorX + count, CursorY);

    /// <summary>Sobe ou desce sem sair da regiao de rolagem quando comeca dentro dela.</summary>
    public void MoveRows(int count)
    {
        int first = CursorY >= _top ? _top : 0, last = CursorY <= _bottom ? _bottom : Rows - 1;
        SetCursor(CursorX, Math.Clamp(CursorY + count, first, last));
    }

    public void CarriageReturn() => SetCursor(0, CursorY);

    /// <summary>Linha do cursor contada a partir da origem em uso (resposta de posicao).</summary>
    public int ReportedRow => OriginMode ? CursorY - _top : CursorY;

    /// <summary>Desce uma linha; na ultima da regiao, rola.</summary>
    public void LineFeed()
    {
        _wrapPending = false;
        if (CursorY == _bottom) ScrollUp(1);
        else if (CursorY < Rows - 1) CursorY++;
    }

    public void ReverseLineFeed()
    {
        _wrapPending = false;
        if (CursorY == _top) ScrollDown(1);
        else if (CursorY > 0) CursorY--;
    }

    private bool _originMode;
    public bool OriginMode
    {
        get => _originMode;
        set { _originMode = value; MoveTo(0, 0); }
    }

    public void SaveCursor()
    {
        var saved = new SavedCursor { X = CursorX, Y = CursorY, WrapPending = _wrapPending, Origin = _originMode, Pen = _pen };
        if (IsAlternate) _savedAlternate = saved;
        else _savedMain = saved;
    }

    public void RestoreCursor()
    {
        var saved = IsAlternate ? _savedAlternate : _savedMain;
        _originMode = saved.Origin;
        _pen = saved.Pen;
        SetCursor(saved.X, saved.Y);
        _wrapPending = saved.WrapPending && CursorX == Columns - 1;
    }

    // ───────────── tabulacao ─────────────
    private static bool[] NewTabs(int columns)
    {
        var tabs = new bool[columns];
        for (int x = 8; x < columns; x += 8) tabs[x] = true;
        return tabs;
    }

    public void Tab(int count)
    {
        int x = CursorX;
        for (; count > 0 && x < Columns - 1; count--)
            do x++; while (x < Columns - 1 && !_tabs[x]);
        // a tabulacao nao desfaz a quebra pendente
        CursorX = x;
    }

    public void BackTab(int count)
    {
        int x = CursorX;
        for (; count > 0 && x > 0; count--)
            do x--; while (x > 0 && !_tabs[x]);
        SetCursor(x, CursorY);
    }

    public void SetTab() => _tabs[CursorX] = true;
    public void ClearTab() => _tabs[CursorX] = false;
    public void ClearAllTabs() => Array.Clear(_tabs);

    // ───────────── apagar, inserir e rolar ─────────────
    /// <summary>Apaga as colunas [from, to) da linha com a cor de fundo em uso.</summary>
    private void Erase(int row, int from, int to)
    {
        var line = _rows[row];
        SplitWide(line, from);
        SplitWide(line, to);
        Array.Fill(line.Cells, new TerminalCell { Back = _pen.Back }, from, to - from);
        if (to == Columns) line.Wrapped = false;
    }

    /// <summary>EL: 0 = do cursor ao fim, 1 = do comeco ao cursor, 2 = a linha toda.</summary>
    public void EraseLine(int part)
    {
        if (part is < 0 or > 2) return;
        Erase(CursorY, part == 0 ? CursorX : 0, part == 1 ? CursorX + 1 : Columns);
        _wrapPending = false;
    }

    /// <summary>ED: 0 = do cursor ao fim, 1 = do comeco ao cursor, 2 = a tela toda, 3 = o historico.</summary>
    public void EraseScreen(int part)
    {
        if (part == 3) { if (!IsAlternate) History.Clear(); return; }
        if (part is < 0 or > 2) return;
        int first = part == 0 ? CursorY + 1 : 0, last = part == 1 ? CursorY - 1 : Rows - 1;
        for (int y = first; y <= last; y++) _rows[y].Clear(_pen.Back);
        if (part != 2) EraseLine(part);
        _wrapPending = false;
    }

    public void EraseCells(int count)
    {
        Erase(CursorY, CursorX, CursorX + Math.Clamp(count, 1, Columns - CursorX));
        _wrapPending = false;
    }

    public void InsertCells(int count)
    {
        count = Math.Clamp(count, 1, Columns - CursorX);
        var line = _rows[CursorY];
        SplitWide(line, CursorX);
        SplitWide(line, Columns - count);
        Array.Copy(line.Cells, CursorX, line.Cells, CursorX + count, Columns - CursorX - count);
        FillMoved(line, CursorX, count);
    }

    public void DeleteCells(int count)
    {
        count = Math.Clamp(count, 1, Columns - CursorX);
        var line = _rows[CursorY];
        SplitWide(line, CursorX);
        SplitWide(line, CursorX + count);
        Array.Copy(line.Cells, CursorX + count, line.Cells, CursorX, Columns - CursorX - count);
        FillMoved(line, Columns - count, count);
    }

    private void FillMoved(TerminalLine line, int from, int count)
    {
        Array.Fill(line.Cells, new TerminalCell { Back = _pen.Back }, from, count);
        line.Wrapped = false;
        _wrapPending = false;
    }

    /// <summary>Regiao de rolagem, inclusive; invalida volta a tela toda.</summary>
    public void SetScrollRegion(int top, int bottom)
    {
        bottom = Math.Min(bottom, Rows - 1);
        if (top < 0 || top >= bottom) return;
        (_top, _bottom) = (top, bottom);
        MoveTo(0, 0);
    }

    public void ScrollUp(int count) => MoveUp(_top, count, keep: _top == 0 && !IsAlternate);
    public void ScrollDown(int count) => MoveDown(_top, count);

    public void InsertLines(int count)
    {
        if (CursorY < _top || CursorY > _bottom) return;
        MoveDown(CursorY, count);
        CarriageReturn();
    }

    public void DeleteLines(int count)
    {
        if (CursorY < _top || CursorY > _bottom) return;
        MoveUp(CursorY, count, keep: false);
        CarriageReturn();
    }

    private void MoveUp(int top, int count, bool keep)
    {
        count = Math.Clamp(count, 1, _bottom - top + 1);
        for (int i = 0; i < count; i++)
        {
            var line = _rows[top];
            if (keep) History.Add(line.Trimmed());
            Array.Copy(_rows, top + 1, _rows, top, _bottom - top);
            line.Clear(_pen.Back);
            _rows[_bottom] = line;
        }
    }

    private void MoveDown(int top, int count)
    {
        count = Math.Clamp(count, 1, _bottom - top + 1);
        for (int i = 0; i < count; i++)
        {
            var line = _rows[_bottom];
            Array.Copy(_rows, top, _rows, top + 1, _bottom - top);
            line.Clear(_pen.Back);
            _rows[top] = line;
        }
    }

    /// <summary>DECALN: enche a tela de E.</summary>
    public void FillWithE()
    {
        foreach (var line in _rows)
        {
            Array.Fill(line.Cells, new TerminalCell { Rune = 'E' });
            line.Wrapped = false;
        }
        (_top, _bottom) = (0, Rows - 1);
        SetCursor(0, 0);
    }

    // ───────────── cores e estilo ─────────────
    public TerminalColor Fore { get => _pen.Fore; set => _pen.Fore = value; }
    public TerminalColor Back { get => _pen.Back; set => _pen.Back = value; }
    public void AddStyle(CellStyle style) => _pen.Style |= style;
    public void RemoveStyle(CellStyle style) => _pen.Style &= ~style;
    public void ResetPen() => _pen = default;

    // ───────────── tela alternativa e reinicio ─────────────
    public void UseAlternate(bool on, bool clear)
    {
        if (on == IsAlternate) return;
        _rows = on ? _alternate : _main;
        if (on && clear)
            foreach (var line in _rows) line.Clear(default);
        _wrapPending = false;
    }

    /// <summary>DECSTR: modos e cores voltam ao padrao; o texto fica.</summary>
    public void SoftReset()
    {
        ResetPen();
        _originMode = InsertMode = ApplicationCursorKeys = false;
        AutoWrap = CursorVisible = true;
        CursorShape = 0;
        (_top, _bottom) = (0, Rows - 1);
        _savedMain = _savedAlternate = default;
    }

    /// <summary>RIS: tudo como no comeco, menos o historico.</summary>
    public void Reset()
    {
        SoftReset();
        _rows = _main;
        foreach (var line in _main) line.Clear(default);
        _tabs = NewTabs(Columns);
        NewLineMode = ReverseScreen = BracketedPaste = FocusEvents = Win32Input = MouseSgr = false;
        MouseMode = 0;
        SetCursor(0, 0);
    }

    private TerminalLine[] NewRows() => Enumerable.Range(0, Rows).Select(_ => new TerminalLine(Columns)).ToArray();
}
