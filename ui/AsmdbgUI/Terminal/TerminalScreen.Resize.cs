namespace AsmdbgUI;

/// <summary>Mudanca de tamanho. O ConPTY redesenha a tela logo depois; o que se faz aqui e a mesma conta que ele, para
/// as linhas que saem por cima irem ao historico uma vez so e o historico acompanhar a largura.</summary>
internal sealed partial class TerminalScreen
{
    public void Resize(int columns, int rows)
    {
        (columns, rows) = (Math.Max(1, columns), Math.Max(1, rows));
        if (columns == Columns && rows == Rows) return;
        bool alternate = IsAlternate, otherWidth = columns != Columns;

        // o cursor que vale para a tela principal: o atual, ou o guardado ao entrar na alternativa
        int x = alternate ? _savedMain.X : CursorX, y = alternate ? _savedMain.Y : CursorY;
        bool pending = alternate ? _savedMain.WrapPending : _wrapPending;
        var (lines, position, line) = (_main.Take(LastUsedRow(_main, y, otherWidth ? 0 : rows) + 1).ToList(), x + (pending ? 1 : 0), y);
        if (otherWidth) (lines, position, line) = Reflow(lines, columns, position, line);
        if (otherWidth) History.Replace(Reflow(Enumerable.Range(0, History.Count).Select(i => History[i]), columns, 0, -1).Lines);

        // como no ConPTY: sobe o que nao cabe, sem perder a linha do cursor; o resto e cortado embaixo
        int above = Math.Clamp(lines.Count - rows, 0, line);
        for (int i = 0; i < above; i++) History.Add(lines[i].Trimmed());
        (Columns, Rows) = (columns, rows);
        _main = Fit(lines.Skip(above));
        _alternate = Fit(_alternate);
        _rows = alternate ? _alternate : _main;

        (x, y, pending) = (Math.Min(position, columns - 1), line - above, position >= columns);
        if (alternate)
        {
            (_savedMain.X, _savedMain.Y, _savedMain.WrapPending) = (x, y, pending);
            SetCursor(CursorX, CursorY);
        }
        else
        {
            SetCursor(x, y);
            _wrapPending = pending;
        }
        (_top, _bottom) = (0, rows - 1);
        if (!otherWidth) return;
        var tabs = NewTabs(columns);
        Array.Copy(_tabs, tabs, Math.Min(_tabs.Length, columns));
        _tabs = tabs;
    }

    /// <summary>Ultima linha com texto (so cor de fundo nao conta), ou a do cursor se ela esta abaixo. As que
    /// cabem em `fit` linhas ficam todas.</summary>
    private static int LastUsedRow(TerminalLine[] rows, int cursorRow, int fit)
    {
        int last = rows.Length - 1;
        while (last > cursorRow && last >= fit && !HasText(rows[last])) last--;
        return last;
    }

    private static bool HasText(TerminalLine line) => Array.Exists(line.Cells, c => c.Rune is not (0 or ' '));

    /// <summary>As linhas no tamanho novo da tela, cortadas ou completadas com branco.</summary>
    private TerminalLine[] Fit(IEnumerable<TerminalLine> lines)
    {
        var fitted = NewRows();
        int y = 0;
        foreach (var line in lines.Take(Rows))
        {
            int count = Math.Min(line.Cells.Length, Columns);
            Array.Copy(line.Cells, fitted[y].Cells, count);
            // a borda nova pode ter cortado um caractere de duas colunas
            if (count > 0 && fitted[y].Cells[count - 1].Has(CellStyle.Wide)) fitted[y].Cells[count - 1] = default;
            fitted[y++].Wrapped = line.Wrapped;
        }
        return fitted;
    }

    /// <summary>Emenda as linhas quebradas e quebra de novo na largura pedida. Devolve tambem onde foi parar o cursor
    /// (a coluna pode ser igual a largura: quebra pendente).</summary>
    private static (List<TerminalLine> Lines, int CursorX, int CursorY) Reflow(IEnumerable<TerminalLine> lines, int columns, int cursorX, int cursorY)
    {
        var result = new List<TerminalLine>();
        var text = new List<TerminalCell>();
        int newX = 0, newY = 0, row = 0, cursorAt = -1;
        TerminalLine? last = null;
        foreach (var line in lines)
        {
            last = line;
            if (row == cursorY) cursorAt = text.Count + cursorX;
            int count = line.Wrapped ? line.Cells.Length : line.UsedLength;
            for (int x = 0; x < count; x++)
                if (!line.Cells[x].Has(CellStyle.WideGap)) text.Add(line.Cells[x]);
            row++;
            if (!line.Wrapped) Flush(false);
        }
        // a ultima continua numa linha que nao esta nesta lista
        if (last is { Wrapped: true }) Flush(true);
        return (result, newX, newY);

        void Flush(bool continues)
        {
            while (cursorAt > text.Count) text.Add(default);
            int start = 0;
            do
            {
                int count = Math.Min(columns, text.Count - start);
                bool split = columns > 1 && count == columns && text[start + count - 1].Has(CellStyle.Wide);
                if (split) count--;
                bool more = start + count < text.Count;
                var cells = new TerminalCell[split ? count + 1 : count];
                text.CopyTo(start, cells, 0, count);
                if (split) cells[count].Style = CellStyle.WideGap;
                if (cursorAt >= start && (cursorAt < start + count || !more)) (newX, newY) = (cursorAt - start, result.Count);
                result.Add(new TerminalLine(cells) { Wrapped = more || continues });
                start += count;
            }
            while (start < text.Count);
            text.Clear();
            cursorAt = -1;
        }
    }
}
