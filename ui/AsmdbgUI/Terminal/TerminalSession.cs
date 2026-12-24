using System.Collections.Concurrent;
using System.Text;

namespace AsmdbgUI;

/// <summary>Um shell rodando num <see cref="PseudoConsole"/>, com a tela dele. A saida chega numa thread propria: quem
/// le a <see cref="Screen"/> faz isso dentro de lock (<see cref="Sync"/>).</summary>
internal sealed class TerminalSession : IDisposable
{
    private const int CloseTimeout = 5000;

    private readonly PseudoConsole _console;
    private readonly TerminalParser _parser;
    private readonly BlockingCollection<string> _input = [];
    private readonly ManualResetEventSlim _exited = new();
    private readonly Thread _reader;
    private bool _started;
    private volatile bool _disposed;

    public object Sync { get; } = new();
    public TerminalScreen Screen { get; }

    // os eventos saem das threads da sessao, nunca da thread da janela
    /// <summary>A tela mudou.</summary>
    public event Action? Changed;
    public event Action? Bell;
    /// <summary>O programa terminou, com o codigo de saida; tudo que ele escreveu ja esta na tela.</summary>
    public event Action<int>? Exited;

    /// <summary>Lanca <see cref="System.ComponentModel.Win32Exception"/> se o programa nao abre. `Begin` comeca a leitura.</summary>
    public TerminalSession(string commandLine, string folder, int columns, int rows, int historyLimit = 10_000)
    {
        Screen = new TerminalScreen(columns, rows, historyLimit);
        _parser = new TerminalParser(Screen) { Reply = Send, Bell = () => { if (!_disposed) Bell?.Invoke(); } };
        _console = PseudoConsole.Start(commandLine, folder, columns, rows);
        _reader = new Thread(ReadOutput) { IsBackground = true, Name = "terminal: saida" };
    }

    public int ProcessId => _console.ProcessId;

    /// <summary>Comeca a ler; chamar depois de ligar os eventos.</summary>
    public void Begin()
    {
        _started = true;
        _reader.Start();
        new Thread(WriteInput) { IsBackground = true, Name = "terminal: entrada" }.Start();
        new Thread(WaitExit) { IsBackground = true, Name = "terminal: fim" }.Start();
    }

    /// <summary>Manda texto como se fosse digitado. Nao espera o programa ler.</summary>
    public void Send(string text)
    {
        // depois do fim do programa nao ha quem leia
        if (text.Length == 0) return;
        try { _input.Add(text); }
        catch (InvalidOperationException) { }
    }

    /// <summary>Manda a tecla; falso se ela so produz texto (que vem no KeyPress).</summary>
    public bool SendKey(Keys keyData)
    {
        string? sequence;
        lock (Sync) sequence = TerminalKeys.Encode(keyData, Screen);
        if (sequence == null) return false;
        Send(sequence);
        return true;
    }

    public void Paste(string text)
    {
        lock (Sync) text = TerminalKeys.Paste(text, Screen);
        Send(text);
    }

    public void SendFocus(bool focused)
    {
        bool wanted;
        lock (Sync) wanted = Screen.FocusEvents;
        if (wanted) Send(focused ? "\x1b[I" : "\x1b[O");
    }

    public void Resize(int columns, int rows)
    {
        lock (Sync)
        {
            if (columns == Screen.Columns && rows == Screen.Rows) return;
            Screen.Resize(columns, rows);
        }
        _console.Resize(columns, rows);
    }

    /// <summary>Fecha o terminal e o que ainda roda nele, sem esperar: um programa pode demorar para sair.</summary>
    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        // fechar tambem depende das threads: sem ninguem lendo, o console nao fecha
        if (!_started) Begin();
        ThreadPool.QueueUserWorkItem(_ =>
        {
            _console.CloseConsole();
            if (!_exited.Wait(CloseTimeout)) _console.Kill();
        });
    }

    private void ReadOutput()
    {
        var buffer = new byte[32 * 1024];
        while (true)
        {
            int count;
            try { count = _console.Output.Read(buffer); }
            catch (IOException) { break; }
            if (count == 0) break;
            lock (Sync) _parser.Write(buffer.AsSpan(0, count));
            if (!_disposed) Changed?.Invoke();
        }
    }

    private void WriteInput()
    {
        try
        {
            foreach (string text in _input.GetConsumingEnumerable())
                _console.Input.Write(Encoding.UTF8.GetBytes(text));
        }
        // o console fechou
        catch (Exception e) when (e is IOException or ObjectDisposedException) { }
    }

    private void WaitExit()
    {
        _console.WaitForExit(Timeout.Infinite);
        _exited.Set();
        int code = _console.ExitCode;
        // so fechando o console a saida chega ao fim
        _console.CloseConsole();
        _reader.Join();
        _input.CompleteAdding();
        _console.Dispose();
        if (!_disposed) Exited?.Invoke(code);
    }
}
