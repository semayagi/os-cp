#pragma once
/*
 * Общие константы, функции работы с ZeroMQ и игровая логика «Быки и коровы».
 *
 * Протокол обмена (одно текстовое сообщение ZeroMQ):
 *   Клиент -> Сервер:
 *     LOGIN <имя>
 *     CREATE <имя_игры> <кол-во_игроков>
 *     JOIN <имя_игры>
 *     FIND
 *     LIST
 *     GUESS <4_цифры>
 *     LEAVE
 *     QUIT
 *
 *   Сервер -> Клиент:
 *     OK <текст>
 *     ERR <текст>
 *     EVENT <текст>
 */

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <random>
#include <string>
#include <utility>
#include <zmq.h>

constexpr const char *kDefaultServerBind = "tcp://*:5555";
constexpr const char *kDefaultClientConnect = "tcp://127.0.0.1:5555";
constexpr int kSecretLength = 4;
constexpr int kMaxPlayersLimit = 10;

// Проверка, что строка — корректное 4-значное число с неповторяющимися цифрами.
inline bool isValidGuess(const std::string &s)
{
    if (static_cast<int>(s.size()) != kSecretLength)
        return false;

    bool used[10] = {false};
    for (char ch : s)
    {
        if (ch < '0' || ch > '9')
            return false;
        int digit = ch - '0';
        if (used[digit])
            return false;
        used[digit] = true;
    }
    return true;
}

// Генерация случайного 4-значного числа с уникальными цифрами.
inline std::string generateSecret(std::mt19937 &rng)
{
    std::string digits = "0123456789";
    std::string result;
    result.reserve(kSecretLength);
    for (int i = 0; i < kSecretLength; ++i)
    {
        std::uniform_int_distribution<size_t> dist(0, digits.size() - 1);
        size_t idx = dist(rng);
        result.push_back(digits[idx]);
        digits.erase(idx, 1);
    }
    return result;
}

// Подсчёт (быки, коровы) для догадки относительно загаданного числа.
inline std::pair<int, int> countBullsAndCows(const std::string &secret, const std::string &guess)
{
    int bulls = 0;
    int cows = 0;
    for (int i = 0; i < kSecretLength; ++i)
    {
        if (guess[i] == secret[i])
        {
            ++bulls;
        }
        else if (secret.find(guess[i]) != std::string::npos)
        {
            ++cows;
        }
    }
    return {bulls, cows};
}

// Безопасный разбор целого числа из строки.
inline bool parseInt(const std::string &text, int &out)
{
    if (text.empty())
        return false;
    errno = 0;
    char *end = nullptr;
    long val = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0')
        return false;
    if (val < INT_MIN || val > INT_MAX)
        return false;
    out = static_cast<int>(val);
    return true;
}

// Приём одного кадра ZeroMQ в строку.
inline bool zmqRecvFrame(void *socket, std::string &out, int flags, bool &hasMore)
{
    zmq_msg_t msg;
    if (zmq_msg_init(&msg) != 0)
        return false;

    int rc = zmq_msg_recv(&msg, socket, flags);
    if (rc == -1)
    {
        zmq_msg_close(&msg);
        return false;
    }

    out.assign(static_cast<const char *>(zmq_msg_data(&msg)), zmq_msg_size(&msg));
    hasMore = (zmq_msg_more(&msg) != 0);
    zmq_msg_close(&msg);
    return true;
}

// Отправка одного кадра ZeroMQ.
inline bool zmqSendFrame(void *socket, const std::string &data, int flags)
{
    int rc = zmq_send(socket, data.data(), data.size(), flags);
    return rc != -1;
}

// Для ROUTER: отправка двухкадрового сообщения [identity][payload].
inline bool routerSend(void *routerSocket, const std::string &clientId, const std::string &payload)
{
    if (!zmqSendFrame(routerSocket, clientId, ZMQ_SNDMORE | ZMQ_DONTWAIT))
        return false;
    return zmqSendFrame(routerSocket, payload, ZMQ_DONTWAIT);
}

// RAII-обёртка для гарантированного освобождения сокета и контекста ZeroMQ
// (включая ветки досрочного выхода и раскрутки стека при исключениях).
struct ZmqGuard
{
    void *context = nullptr;
    void *socket = nullptr;

    ZmqGuard() = default;
    ZmqGuard(const ZmqGuard &) = delete;
    ZmqGuard &operator=(const ZmqGuard &) = delete;

    ~ZmqGuard() noexcept
    {
        if (socket != nullptr)
            zmq_close(socket);
        if (context != nullptr)
            zmq_ctx_term(context);
    }
};
