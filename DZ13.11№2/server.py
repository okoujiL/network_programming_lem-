#!/usr/bin/env python3
"""ДЗ 3: TCP-сервер «калькулятор».

Протокол (см. README.md): каждое сообщение = 4 байта длины (big-endian, как htonl)
+ тело в UTF-8. Запрос: выражение. Ответ: "OK <число>" или "ERR <причина>".
Запуск: python server.py [порт]     (по умолчанию 9000)
"""
import errno
import socket
import struct
import sys

HOST = "0.0.0.0"
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 9000
MAX_LEN = 1_048_576          # больше 1 МиБ в одном сообщении не принимаем
CLIENT_TIMEOUT = 30          # молчащий клиент не должен держать сервер вечно


# ---------- чтение и запись с границами ----------
def recv_exact(conn, n):
    """Читает ровно n байт циклом. Возвращает (данные, число вызовов recv).
    Данные None - соединение закрыто до начала сообщения (нормальный конец)."""
    chunks, got, calls = [], 0, 0
    while got < n:
        part = conn.recv(n - got)            # EINTR Python повторяет сам (PEP 475)
        calls += 1
        if not part:                         # recv() == 0: собеседник закрыл соединение
            if got == 0:
                return None, calls
            raise ConnectionError("соединение закрыто посреди сообщения")
        chunks.append(part)
        got += len(part)
    return b"".join(chunks), calls


def send_msg(conn, text):
    body = text.encode("utf-8")
    conn.sendall(struct.pack("!I", len(body)) + body)   # sendall повторяет send() до конца


# ---------- калькулятор (алгоритм сортировочной станции, без eval) ----------
class CalcError(Exception):
    pass


PREC = {"+": 1, "-": 1, "*": 2, "/": 2, "//": 2, "%": 2, "neg": 3, "**": 4}
RIGHT = {"**", "neg"}


def tokenize(s):
    toks, i = [], 0
    while i < len(s):
        c = s[i]
        if c.isspace():
            i += 1
        elif c.isdigit() or (c == "." and i + 1 < len(s) and s[i + 1].isdigit()):
            j = i
            while j < len(s) and (s[j].isdigit() or s[j] == "."):
                j += 1
            raw = s[i:j]
            try:
                toks.append(float(raw) if "." in raw else int(raw))
            except ValueError:
                raise CalcError(f"неверное число '{raw}'")
            i = j
        elif s.startswith("**", i) or s.startswith("//", i):
            toks.append(s[i:i + 2])
            i += 2
        elif c in "+-*/%()":
            toks.append(c)
            i += 1
        else:
            raise CalcError(f"недопустимый символ '{c}'")
    return toks


def to_rpn(toks):
    out, ops, expect = [], [], True          # expect: ждём число, '(' или унарный минус
    for t in toks:
        if isinstance(t, (int, float)):
            if not expect:
                raise CalcError("ожидался оператор")
            out.append(t)
            expect = False
        elif t == "(":
            if not expect:
                raise CalcError("ожидался оператор перед '('")
            ops.append(t)
        elif t == ")":
            if expect:
                raise CalcError("лишняя ')' или пустые скобки")
            while ops and ops[-1] != "(":
                out.append(ops.pop())
            if not ops:
                raise CalcError("лишняя ')'")
            ops.pop()
        elif expect:
            if t == "-":
                ops.append("neg")
            elif t != "+":
                raise CalcError(f"оператор '{t}' без левого операнда")
        else:
            while ops and ops[-1] != "(" and (
                PREC[ops[-1]] > PREC[t] or (PREC[ops[-1]] == PREC[t] and t not in RIGHT)
            ):
                out.append(ops.pop())
            ops.append(t)
            expect = True
    if expect:
        raise CalcError("выражение неполное")
    while ops:
        if ops[-1] == "(":
            raise CalcError("не закрыта '('")
        out.append(ops.pop())
    return out


def apply(op, a, b):
    try:
        if op == "+": return a + b
        if op == "-": return a - b
        if op == "*": return a * b
        if op == "/": return a / b
        if op == "//": return a // b
        if op == "%": return a % b
        if op == "**":
            if isinstance(a, int) and isinstance(b, int) and abs(b) > 0 \
                    and a.bit_length() * abs(b) > 100_000:
                raise CalcError("результат слишком велик")
            return a ** b
    except ZeroDivisionError:
        raise CalcError("деление на ноль")
    except OverflowError:
        raise CalcError("результат слишком велик")


def calculate(expr):
    if not expr.strip():
        raise CalcError("пустое выражение")
    st = []
    for t in to_rpn(tokenize(expr)):
        if isinstance(t, (int, float)):
            st.append(t)
        elif t == "neg":
            st.append(-st.pop())
        else:
            b, a = st.pop(), st.pop()
            st.append(apply(t, a, b))
    res = st[0]
    if isinstance(res, complex):
        raise CalcError("результат не вещественный")
    if isinstance(res, float) and (res != res or res in (float("inf"), float("-inf"))):
        raise CalcError("результат слишком велик")
    try:
        return str(res)
    except ValueError:
        raise CalcError("результат слишком велик")


# ---------- обслуживание клиента ----------
def serve_client(conn, peer, num):
    conn.settimeout(CLIENT_TIMEOUT)
    tag = f"[клиент {num} {peer[0]}:{peer[1]}]"
    n_req = 0
    while True:
        header, c1 = recv_exact(conn, 4)
        if header is None:
            print(f"{tag} закрыл соединение, запросов: {n_req}")
            return
        (length,) = struct.unpack("!I", header)
        if length == 0 or length > MAX_LEN:
            send_msg(conn, f"ERR недопустимая длина сообщения: {length}")
            print(f"{tag} недопустимая длина {length}, соединение закрыто")
            return                                   # синхронизация потока потеряна
        body, c2 = recv_exact(conn, length)
        if body is None:
            raise ConnectionError("соединение закрыто посреди сообщения")
        n_req += 1
        try:
            expr = body.decode("utf-8")
            reply = "OK " + calculate(expr)
        except UnicodeDecodeError:
            expr, reply = "<не UTF-8>", "ERR тело не в кодировке UTF-8"
        except CalcError as e:
            reply = f"ERR {e}"
        shown = expr if len(expr) <= 40 else expr[:37] + "..."
        print(f"{tag} запрос #{n_req}: длина {length} Б, recv x{c1 + c2}, '{shown}' -> {reply[:60]}")
        send_msg(conn, reply)


def main():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    if sys.platform == "win32":
        # На Windows SO_REUSEADDR разрешает занять чужой порт; нужен EXCLUSIVEADDRUSE
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
    else:
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        srv.bind((HOST, PORT))
    except OSError as e:
        if e.errno in (errno.EADDRINUSE, 10048, 10013):
            print(f"bind: порт {PORT} уже занят другим процессом", file=sys.stderr)
        else:
            print(f"bind: {e}", file=sys.stderr)
        return 1
    srv.listen(16)
    print(f"Калькулятор слушает порт {PORT} (Ctrl+C - остановить)")
    num = 0
    try:
        while True:
            conn, peer = srv.accept()
            num += 1
            print(f"[клиент {num} {peer[0]}:{peer[1]}] подключился")
            with conn:
                try:
                    serve_client(conn, peer, num)
                except socket.timeout:
                    print(f"[клиент {num}] молчит {CLIENT_TIMEOUT} с, отключаем")
                except (ConnectionError, OSError) as e:
                    print(f"[клиент {num}] обрыв соединения: {e}")
    except KeyboardInterrupt:
        print("\nСервер остановлен")
    finally:
        srv.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
