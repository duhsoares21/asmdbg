using System.Buffers.Binary;
using System.Globalization;

namespace AsmdbgUI;

/// <summary>Os 128 bits de um XMM (campo "vectors" do estado do servidor) e as leituras deles. O elemento 0
/// de cada leitura e o dos bits baixos.</summary>
public sealed class VectorValue
{
    private readonly byte[] _bytes;   // byte 0 = bits 7-0

    private VectorValue(byte[] bytes) => _bytes = bytes;

    /// <summary>"f00f…01": 32 algarismos hex, bit 127 primeiro; null se nao for isso.</summary>
    public static VectorValue? Parse(string? hex)
    {
        if (hex is not { Length: 32 } || !hex.All(char.IsAsciiHexDigit)) return null;
        var bytes = Convert.FromHexString(hex);
        Array.Reverse(bytes);
        return new VectorValue(bytes);
    }

    public string Hex => "0x" + Convert.ToHexString(_bytes.Reverse().ToArray());
    public float[] Floats => Read(4, s => BinaryPrimitives.ReadSingleLittleEndian(s));
    public double[] Doubles => Read(8, s => BinaryPrimitives.ReadDoubleLittleEndian(s));
    public int[] Int32s => Read(4, s => BinaryPrimitives.ReadInt32LittleEndian(s));
    public sbyte[] Int8s => Read(1, s => (sbyte)s[0]);

    private delegate T Reader<T>(ReadOnlySpan<byte> element);

    private T[] Read<T>(int size, Reader<T> read)
    {
        var values = new T[16 / size];
        for (int i = 0; i < values.Length; i++) values[i] = read(_bytes.AsSpan(i * size, size));
        return values;
    }

    /// <summary>As leituras como texto, elemento 0 primeiro. digits = 0: todos os algarismos necessarios.</summary>
    public (string Type, string[] Elements)[] Readings(int digits = 0)
    {
        string format = digits > 0 ? "G" + digits.ToString(CultureInfo.InvariantCulture) : "R";
        var inv = CultureInfo.InvariantCulture;
        return
        [
            ("float", [.. Floats.Select(v => v.ToString(format, inv))]),
            ("double", [.. Doubles.Select(v => v.ToString(format, inv))]),
            ("int32", [.. Int32s.Select(v => v.ToString(inv))]),
            ("int8", [.. Int8s.Select(v => v.ToString(inv))]),
        ];
    }
}
