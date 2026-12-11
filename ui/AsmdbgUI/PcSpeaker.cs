using System.Runtime.InteropServices;

namespace AsmdbgUI;

/// <summary>X6: alto-falante do PC emulado. O servidor manda a frequencia do canal 2 do PIT (0 = mudo) e
/// esta classe toca uma onda quadrada pelo waveOut do Windows (winmm), em blocos de 20 ms, com a fase
/// continua entre os blocos (sem estalo quando a frequencia muda).</summary>
public sealed class PcSpeaker : IDisposable
{
    public const int Rate = 22050;
    private const int BlockSamples = Rate / 50;      // 20 ms
    private const int Blocks = 4;
    private const int Amplitude = 22;                // volume baixo: 8 bits sem sinal em volta de 128

    private volatile int _freq;
    private IntPtr _wave;
    private readonly IntPtr[] _hdr = new IntPtr[Blocks];
    private readonly IntPtr[] _data = new IntPtr[Blocks];
    private Thread? _thread;
    private volatile bool _stop;
    private double _phase;

    /// <summary>Frequencia atual em Hz (0 = mudo). Abre o dispositivo de som na primeira nota.</summary>
    public int Frequency
    {
        get => _freq;
        set
        {
            _freq = value is >= 20 and <= 20000 ? value : 0;
            if (_freq != 0 && _thread == null) Start();
        }
    }

    public bool Available { get; private set; } = true;

    /// <summary>Amostras da onda quadrada (8 bits, mono) a partir da fase; devolve a fase seguinte.</summary>
    public static double Fill(byte[] buf, double phase, int freq, int rate = Rate)
    {
        if (freq <= 0)
        {
            Array.Fill(buf, (byte)128);
            return phase;
        }
        double step = (double)freq / rate;
        for (int i = 0; i < buf.Length; i++)
        {
            buf[i] = (byte)(phase < 0.5 ? 128 + Amplitude : 128 - Amplitude);
            phase += step;
            if (phase >= 1) phase -= Math.Floor(phase);
        }
        return phase;
    }

    private void Start()
    {
        var fmt = new WaveFormat { wFormatTag = 1, nChannels = 1, nSamplesPerSec = Rate, nAvgBytesPerSec = Rate, nBlockAlign = 1, wBitsPerSample = 8 };
        if (waveOutOpen(out _wave, WAVE_MAPPER, ref fmt, IntPtr.Zero, IntPtr.Zero, 0) != 0)
        {
            Available = false;
            _thread = new Thread(() => { }) { IsBackground = true };   // sem dispositivo: nao tenta de novo
            return;
        }
        int hsize = Marshal.SizeOf<WaveHdr>();
        for (int i = 0; i < Blocks; i++)
        {
            _data[i] = Marshal.AllocHGlobal(BlockSamples);
            _hdr[i] = Marshal.AllocHGlobal(hsize);
            Marshal.StructureToPtr(new WaveHdr { lpData = _data[i], dwBufferLength = BlockSamples }, _hdr[i], false);
            waveOutPrepareHeader(_wave, _hdr[i], (uint)hsize);
        }
        _thread = new Thread(Loop) { IsBackground = true, Name = "asmdbg-speaker" };
        _thread.Start();
    }

    private void Loop()
    {
        int hsize = Marshal.SizeOf<WaveHdr>();
        int flagsAt = (int)Marshal.OffsetOf<WaveHdr>(nameof(WaveHdr.dwFlags));
        var buf = new byte[BlockSamples];
        var queued = new bool[Blocks];
        while (!_stop)
        {
            for (int i = 0; i < Blocks; i++)
            {
                if (queued[i] && (Marshal.ReadInt32(_hdr[i], flagsAt) & WHDR_DONE) == 0) continue;
                _phase = Fill(buf, _phase, _freq);
                Marshal.Copy(buf, 0, _data[i], BlockSamples);
                Marshal.WriteInt32(_hdr[i], flagsAt, Marshal.ReadInt32(_hdr[i], flagsAt) & ~WHDR_DONE);
                waveOutWrite(_wave, _hdr[i], (uint)hsize);
                queued[i] = true;
            }
            Thread.Sleep(5);
        }
    }

    public void Dispose()
    {
        _stop = true;
        if (_wave == IntPtr.Zero) return;
        _thread?.Join(200);
        waveOutReset(_wave);
        int hsize = Marshal.SizeOf<WaveHdr>();
        for (int i = 0; i < Blocks; i++)
        {
            if (_hdr[i] == IntPtr.Zero) continue;
            waveOutUnprepareHeader(_wave, _hdr[i], (uint)hsize);
            Marshal.FreeHGlobal(_hdr[i]);
            Marshal.FreeHGlobal(_data[i]);
        }
        waveOutClose(_wave);
        _wave = IntPtr.Zero;
    }

    private const int WHDR_DONE = 1;
    private static readonly IntPtr WAVE_MAPPER = new(-1);

    [StructLayout(LayoutKind.Sequential)]
    private struct WaveFormat
    {
        public ushort wFormatTag, nChannels;
        public uint nSamplesPerSec, nAvgBytesPerSec;
        public ushort nBlockAlign, wBitsPerSample, cbSize;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct WaveHdr
    {
        public IntPtr lpData;
        public uint dwBufferLength, dwBytesRecorded;
        public IntPtr dwUser;
        public int dwFlags;
        public uint dwLoops;
        public IntPtr lpNext, reserved;
    }

    [DllImport("winmm.dll")] private static extern int waveOutOpen(out IntPtr hwo, IntPtr device, ref WaveFormat fmt, IntPtr callback, IntPtr instance, uint flags);
    [DllImport("winmm.dll")] private static extern int waveOutPrepareHeader(IntPtr hwo, IntPtr hdr, uint size);
    [DllImport("winmm.dll")] private static extern int waveOutUnprepareHeader(IntPtr hwo, IntPtr hdr, uint size);
    [DllImport("winmm.dll")] private static extern int waveOutWrite(IntPtr hwo, IntPtr hdr, uint size);
    [DllImport("winmm.dll")] private static extern int waveOutReset(IntPtr hwo);
    [DllImport("winmm.dll")] private static extern int waveOutClose(IntPtr hwo);
}
