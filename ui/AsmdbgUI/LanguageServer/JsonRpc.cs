using System.Collections.Concurrent;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Erro devolvido pelo outro lado (ou dado por nos a um pedido dele).</summary>
public sealed class RpcException(int code, string message) : Exception(message)
{
    public const int MethodNotFound = -32601, InternalError = -32603;
    public int Code { get; } = code;
}

/// <summary>JSON-RPC 2.0 com o cabecalho Content-Length do LSP sobre dois streams. Le e escreve em threads proprias: um
/// servidor que parou de ler nao trava a janela. Os eventos chegam na thread de leitura.</summary>
public sealed class JsonRpc(Stream input, Stream output) : IDisposable
{
    private const int MaxMessage = 256 << 20;
    private static readonly JsonSerializerOptions Write = new() { Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping, MaxDepth = 256 };
    private static readonly JsonDocumentOptions Read = new() { MaxDepth = 256 };
    private readonly Dictionary<int, TaskCompletionSource<JsonNode?>> _pending = [];
    private readonly BlockingCollection<byte[]> _outgoing = [];
    private int _nextId;
    private bool _closed;

    public event Action<string, JsonNode?>? Notified;
    /// <summary>Pedido do servidor: devolve o resultado ou lanca RpcException.</summary>
    public Func<string, JsonNode?, JsonNode?>? Asked { get; set; }
    /// <summary>Pedido que precisa de tempo (aplicar uma edicao na janela); null = nao e dele, vai para o Asked.</summary>
    public Func<string, JsonNode?, Task<JsonNode?>?>? AskedLater { get; set; }
    /// <summary>A conversa acabou (uma vez so): o servidor fechou a saida ou mandou algo que nao e LSP.</summary>
    public event Action? Closed;

    public void Start()
    {
        new Thread(ReadLoop) { IsBackground = true, Name = "LSP leitura" }.Start();
        new Thread(WriteLoop) { IsBackground = true, Name = "LSP escrita" }.Start();
    }

    public async Task<JsonNode?> Request(string method, JsonNode? parameters, CancellationToken cancel = default)
    {
        var answer = new TaskCompletionSource<JsonNode?>(TaskCreationOptions.RunContinuationsAsynchronously);
        int id;
        lock (_pending)
        {
            if (_closed) throw new RpcException(RpcException.InternalError, "o language server nao esta mais rodando");
            id = ++_nextId;
            _pending[id] = answer;
        }
        Send(new JsonObject { ["jsonrpc"] = "2.0", ["id"] = id, ["method"] = method, ["params"] = parameters });
        using var registration = cancel.Register(() =>
        {
            lock (_pending) if (!_pending.Remove(id)) return;
            Notify("$/cancelRequest", new JsonObject { ["id"] = id });
            answer.TrySetCanceled(cancel);
        });
        return await answer.Task;
    }

    public void Notify(string method, JsonNode? parameters) =>
        Send(new JsonObject { ["jsonrpc"] = "2.0", ["method"] = method, ["params"] = parameters });

    private void Send(JsonObject message)
    {
        if (message["params"] == null) message.Remove("params");
        byte[] body = Encoding.UTF8.GetBytes(message.ToJsonString(Write));
        try { _outgoing.Add([.. Encoding.ASCII.GetBytes($"Content-Length: {body.Length}\r\n\r\n"), .. body]); }
        catch (InvalidOperationException) { } // ja fechou
    }

    private void WriteLoop()
    {
        try
        {
            foreach (var bytes in _outgoing.GetConsumingEnumerable())
            {
                output.Write(bytes);
                output.Flush();
            }
            output.Dispose();
        }
        catch (Exception ex) when (ex is IOException or ObjectDisposedException or InvalidOperationException) { }
    }

    private void ReadLoop()
    {
        try
        {
            using var buffered = new BufferedStream(input, 1 << 16);
            while (ReadHeader(buffered) is int length)
            {
                var body = new byte[length];
                buffered.ReadExactly(body);
                JsonObject? message;
                try { message = JsonNode.Parse(body, documentOptions: Read) as JsonObject; }
                catch (JsonException) { continue; }
                try { if (message != null) Dispatch(message); }
                // resposta fora do formato: perde-se a mensagem, nao a conversa
                catch (Exception ex) when (ex is InvalidOperationException or FormatException or ArgumentException) { }
            }
        }
        catch (Exception ex) when (ex is IOException or ObjectDisposedException or InvalidDataException) { }
        Close();
    }

    /// <summary>Tamanho do corpo, ou null no fim da conversa.</summary>
    private static int? ReadHeader(Stream stream)
    {
        int length = -1;
        var line = new StringBuilder();
        while (true)
        {
            int b = stream.ReadByte();
            if (b < 0) return null;
            if (b != '\n')
            {
                if (line.Length > 4096) throw new InvalidDataException("cabecalho invalido");
                line.Append((char)b);
                continue;
            }
            string text = line.ToString().TrimEnd('\r');
            line.Clear();
            if (text.Length == 0)
            {
                if (length >= 0) return length;
                continue; // linha solta antes do cabecalho
            }
            if (!text.StartsWith("Content-Length:", StringComparison.OrdinalIgnoreCase)) continue;
            if (!int.TryParse(text["Content-Length:".Length..].Trim(), out length) || length is < 0 or > MaxMessage)
                throw new InvalidDataException("Content-Length invalido");
        }
    }

    private void Dispatch(JsonObject message)
    {
        var id = message["id"];
        if (message["method"]?.GetValue<string>() is not { } method)
        {
            TaskCompletionSource<JsonNode?>? answer;
            lock (_pending) if (id == null || !_pending.Remove(id.GetValue<int>(), out answer)) return;
            if (message["error"] is JsonObject error)
                answer.TrySetException(new RpcException(error["code"]?.GetValue<int>() ?? 0, error["message"]?.GetValue<string>() ?? "erro"));
            else answer.TrySetResult(message["result"]);
            return;
        }
        if (id == null) { Notified?.Invoke(method, message["params"]); return; }
        var reply = new JsonObject { ["jsonrpc"] = "2.0", ["id"] = id.DeepClone() };
        if (AskedLater?.Invoke(method, message["params"]) is { } later) { _ = ReplyLater(later, reply); return; }
        try { reply["result"] = Asked?.Invoke(method, message["params"]); }
        catch (RpcException ex) { reply["error"] = new JsonObject { ["code"] = ex.Code, ["message"] = ex.Message }; }
        Send(reply);
    }

    private async Task ReplyLater(Task<JsonNode?> answer, JsonObject reply)
    {
        try { reply["result"] = await answer; }
        catch (Exception ex) { reply["error"] = new JsonObject { ["code"] = RpcException.InternalError, ["message"] = ex.Message }; }
        Send(reply);
    }

    private void Close()
    {
        List<TaskCompletionSource<JsonNode?>> waiting;
        lock (_pending)
        {
            if (_closed) return;
            _closed = true;
            waiting = [.. _pending.Values];
            _pending.Clear();
        }
        _outgoing.CompleteAdding();
        foreach (var w in waiting) w.TrySetException(new RpcException(RpcException.InternalError, "o language server fechou"));
        Closed?.Invoke();
    }

    /// <summary>Termina de escrever o que esta na fila e fecha a entrada do servidor.</summary>
    public void Dispose()
    {
        try { _outgoing.CompleteAdding(); }
        catch (ObjectDisposedException) { }
    }
}
