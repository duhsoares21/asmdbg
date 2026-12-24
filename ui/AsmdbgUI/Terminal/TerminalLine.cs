using System.Text;

namespace AsmdbgUI;

[Flags]
internal enum CellStyle : ushort
{
    None = 0,
    Bold = 1, Faint = 2, Italic = 4, Underline = 8, Blink = 16, Inverse = 32, Hidden = 64, Strike = 128,
    /// <summary>Primeira coluna de um caractere de duas.</summary>
    Wide = 256,
    /// <summary>Segunda coluna de um caractere de duas.</summary>
    WideTail = 512,
    /// <summary>Ultima coluna que sobrou porque o caractere de duas foi para a linha de baixo: nao e texto.</summary>
    WideGap = 1024,
}

/// <summary>Cor de uma celula: a padrao do tema, uma da paleta (0-255) ou RGB.</summary>
internal readonly record struct TerminalColor(int Value)
{
    private const int IndexTag = 1 << 24, RgbTag = 2 << 24;

    public static TerminalColor Indexed(int index) => new(IndexTag | (index & 255));
    public static TerminalColor FromRgb(int r, int g, int b) => new(RgbTag | (r & 255) << 16 | (g & 255) << 8 | (b & 255));

    public bool IsDefault => Value == 0;
    public bool IsRgb => (Value & RgbTag) != 0;
    /// <summary>Numero na paleta; so vale quando nao e padrao nem RGB.</summary>
    public int Index => Value & 255;
    public Color Rgb => Color.FromArgb(255, (Value >> 16) & 255, (Value >> 8) & 255, Value & 255);
}

internal struct TerminalCell
{
    /// <summary>Caractere (codigo Unicode); 0 = nada escrito.</summary>
    public int Rune;
    public TerminalColor Fore, Back;
    public CellStyle Style;
    /// <summary>Acentos combinantes desenhados sobre o caractere.</summary>
    public string? Marks;

    public readonly bool Has(CellStyle style) => (Style & style) != 0;
    /// <summary>Igual a uma celula nunca escrita: pode ser cortada do fim da linha.</summary>
    public readonly bool IsBlank => Rune is 0 or ' ' && Back.IsDefault && Marks == null && (Style & ~CellStyle.Bold) == 0;
}

/// <summary>Uma linha do terminal. No historico ela guarda so ate a ultima celula escrita.</summary>
internal sealed class TerminalLine(TerminalCell[] cells)
{
    public TerminalCell[] Cells = cells;
    /// <summary>O texto passou da ultima coluna e continua na linha de baixo.</summary>
    public bool Wrapped;

    public TerminalLine(int columns) : this(new TerminalCell[columns]) { }

    /// <summary>A celula da coluna; em branco depois do fim da linha.</summary>
    public TerminalCell this[int column] => column < Cells.Length ? Cells[column] : default;

    /// <summary>Colunas ate a ultima celula escrita.</summary>
    public int UsedLength
    {
        get
        {
            int n = Cells.Length;
            while (n > 0 && Cells[n - 1].IsBlank) n--;
            return n;
        }
    }

    public void Clear(TerminalColor back)
    {
        Array.Fill(Cells, new TerminalCell { Back = back });
        Wrapped = false;
    }

    /// <summary>Copia para o historico, sem o branco do fim (que so conta se o texto continua embaixo).</summary>
    public TerminalLine Trimmed() => new(Cells[..(Wrapped ? Cells.Length : UsedLength)]) { Wrapped = Wrapped };

    /// <summary>Texto das colunas [from, to), com espacos no lugar do que nao foi escrito.</summary>
    public void AppendText(StringBuilder text, int from, int to)
    {
        for (int x = from; x < Math.Min(to, Cells.Length); x++)
        {
            ref readonly var cell = ref Cells[x];
            if (cell.Has(CellStyle.WideTail | CellStyle.WideGap)) continue;
            if (cell.Rune == 0) text.Append(' ');
            else text.Append(char.ConvertFromUtf32(cell.Rune)).Append(cell.Marks);
        }
    }

    public override string ToString()
    {
        var text = new StringBuilder();
        AppendText(text, 0, UsedLength);
        return text.ToString().TrimEnd(' ');
    }
}

/// <summary>As linhas que ja subiram para fora da tela: passando do limite, as mais antigas saem.</summary>
internal sealed class TerminalHistory(int limit)
{
    private readonly List<TerminalLine> _lines = [];
    private int _first;

    public int Limit => limit;
    public int Count => _lines.Count;
    /// <summary>Quantas linhas ja sairam pelo comeco: quem guarda numero de linha desconta a diferenca.</summary>
    public long Dropped { get; private set; }

    public TerminalLine this[int index] => _lines[(_first + index) % _lines.Count];

    public void Add(TerminalLine line)
    {
        if (limit == 0) { Dropped++; return; }
        if (_lines.Count < limit) { _lines.Add(line); return; }
        _lines[_first] = line;
        _first = (_first + 1) % limit;
        Dropped++;
    }

    public void Clear()
    {
        Dropped += _lines.Count;
        _lines.Clear();
        _first = 0;
    }

    /// <summary>Troca o conteudo todo (as linhas foram quebradas em outra largura).</summary>
    public void Replace(IEnumerable<TerminalLine> lines)
    {
        var all = lines.ToList();
        _lines.Clear();
        _first = 0;
        _lines.AddRange(all.Skip(Math.Max(0, all.Count - limit)));
    }
}
