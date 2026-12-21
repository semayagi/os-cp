/*
 * Клиент игры «Быки и коровы» (курсовой проект, вариант 10).
 *
 * Архитектура:
 *   Один сокет ZMQ_DEALER подключается к серверу (ZMQ_ROUTER).
 *   В цикле zmq_poll одновременно слушаем stdin (клавиатуру) и сокет ZeroMQ:
 *   поэтому уведомления от сервера (вход других игроков, старт игры, чужие ходы,
 *   победа) появляются сразу, не дожидаясь нажатия Enter.
 *
 * Использование:
 *   ./client [адрес_сервера]     (по умолчанию tcp://127.0.0.1:5555)
 */

#include "protocol.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <exception>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <zmq.h>

namespace
{

volatile sig_atomic_t gStop = 0;

void handleSignal(int)
{
    gStop = 1;
}

void printHelp()
{
    std::cout
        << "Команды:\n"
        << "  create <имя_игры> <кол-во_игроков>  — создать новую игру\n"
        << "  join <имя_игры>                     — войти в игру по имени\n"
        << "  find                                — найти свободную игру автоматически\n"
        << "  list                                — список всех игр на сервере\n"
        << "  guess <4_цифры>  (или просто 4 цифры) — сделать догадку\n"
        << "  leave                               — выйти из текущей игры в лобби\n"
        << "  help                                — показать справку\n"
        << "  quit                                — выход из программы\n";
}

void printServerMessage(const std::string &msg)
{
    if (msg.rfind("OK ", 0) == 0)
    {
        std::cout << msg.substr(3) << "\n";
    }
    else if (msg.rfind("ERR ", 0) == 0)
    {
        std::cout << "Ошибка: " << msg.substr(4) << "\n";
    }
    else if (msg.rfind("EVENT ", 0) == 0)
    {
        std::cout << msg.substr(6) << "\n";
    }
    else
    {
        std::cout << msg << "\n";
    }
    std::cout.flush();
}

// Преобразует строку пользователя в команду протокола и отправляет на сервер.
// Возвращает false, если пользователь хочет выйти.
bool handleUserLine(void *dealer, const std::string &line)
{
    std::istringstream in(line);
    std::string cmd;
    if (!(in >> cmd))
        return true;

    if (cmd == "quit" || cmd == "exit")
    {
        zmqSendFrame(dealer, "QUIT", 0);
        return false;
    }
    if (cmd == "help")
    {
        printHelp();
        return true;
    }
    if (cmd == "create")
    {
        std::string name, count;
        if (!(in >> name >> count))
        {
            std::cout << "Использование: create <имя_игры> <кол-во_игроков>\n";
            return true;
        }
        zmqSendFrame(dealer, "CREATE " + name + " " + count, 0);
        return true;
    }
    if (cmd == "join")
    {
        std::string name;
        if (!(in >> name))
        {
            std::cout << "Использование: join <имя_игры>\n";
            return true;
        }
        zmqSendFrame(dealer, "JOIN " + name, 0);
        return true;
    }
    if (cmd == "find")
    {
        zmqSendFrame(dealer, "FIND", 0);
        return true;
    }
    if (cmd == "list")
    {
        zmqSendFrame(dealer, "LIST", 0);
        return true;
    }
    if (cmd == "leave")
    {
        zmqSendFrame(dealer, "LEAVE", 0);
        return true;
    }
    if (cmd == "guess")
    {
        std::string num;
        if (!(in >> num))
        {
            std::cout << "Использование: guess <4_уникальные_цифры>\n";
            return true;
        }
        zmqSendFrame(dealer, "GUESS " + num, 0);
        return true;
    }

    // Удобство: если игрок просто ввёл 4 цифры (например, 1234), считаем это догадкой.
    if (isValidGuess(cmd))
    {
        zmqSendFrame(dealer, "GUESS " + cmd, 0);
        return true;
    }

    std::cout << "Неизвестная команда. Введите 'help' для списка команд.\n";
    return true;
}

} // namespace

int main(int argc, char *argv[])
{
    try
    {
        std::cout << std::unitbuf;
        const std::string endpoint = (argc >= 2) ? argv[1] : kDefaultClientConnect;

        std::signal(SIGINT, handleSignal);
        std::signal(SIGTERM, handleSignal);

        std::string inputBuffer;
        std::string nickname = "Player";
        std::cout << "Введите ваш никнейм (без пробелов): " << std::flush;
        while (!gStop)
        {
            char buf[256];
            ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
            if (n == -1)
            {
                if (errno == EINTR)
                    continue;
                break;
            }
            if (n == 0)
                break;
            inputBuffer.append(buf, static_cast<size_t>(n));
            size_t pos = inputBuffer.find('\n');
            if (pos != std::string::npos)
            {
                std::string firstLine = inputBuffer.substr(0, pos);
                inputBuffer.erase(0, pos + 1);
                std::istringstream iss(firstLine);
                if (!(iss >> nickname))
                    nickname = "Player";
                break;
            }
        }

        ZmqGuard zmq;
        zmq.context = zmq_ctx_new();
        if (zmq.context == nullptr)
        {
            std::fprintf(stderr, "zmq_ctx_new: %s\n", zmq_strerror(zmq_errno()));
            return 1;
        }

        zmq.socket = zmq_socket(zmq.context, ZMQ_DEALER);
        if (zmq.socket == nullptr)
        {
            std::fprintf(stderr, "zmq_socket: %s\n", zmq_strerror(zmq_errno()));
            return 1;
        }

        int linger = 0;
        if (zmq_setsockopt(zmq.socket, ZMQ_LINGER, &linger, sizeof(linger)) != 0)
        {
            std::fprintf(stderr, "zmq_setsockopt(ZMQ_LINGER): %s\n", zmq_strerror(zmq_errno()));
            return 1;
        }

        if (zmq_connect(zmq.socket, endpoint.c_str()) != 0)
        {
            std::fprintf(stderr, "zmq_connect(%s): %s\n", endpoint.c_str(), zmq_strerror(zmq_errno()));
            return 1;
        }

        if (!zmqSendFrame(zmq.socket, "LOGIN " + nickname, 0))
        {
            std::fprintf(stderr, "Не удалось отправить LOGIN: %s\n", zmq_strerror(zmq_errno()));
            return 1;
        }

        std::cout << "Подключено к " << endpoint << "\n";
        printHelp();

        bool running = true;

        // Если вместе с никнеймом уже пришли следующие строки (например, при вставке из буфера),
        // обработаем их сразу.
        size_t pendingPos = 0;
        while (running && (pendingPos = inputBuffer.find('\n')) != std::string::npos)
        {
            std::string line = inputBuffer.substr(0, pendingPos);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            inputBuffer.erase(0, pendingPos + 1);
            if (!handleUserLine(zmq.socket, line))
                running = false;
        }

        while (running && !gStop)
        {
            zmq_pollitem_t items[2] = {
                {nullptr, STDIN_FILENO, ZMQ_POLLIN, 0},
                {zmq.socket, 0, ZMQ_POLLIN, 0},
            };

            int rc = zmq_poll(items, 2, 100);
            if (rc == -1)
            {
                if (zmq_errno() == EINTR)
                    continue;
                std::fprintf(stderr, "zmq_poll: %s\n", zmq_strerror(zmq_errno()));
                break;
            }

            // 1. Входящие сообщения от сервера
            if (items[1].revents & ZMQ_POLLIN)
            {
                std::string msg;
                bool hasMore = false;
                while (zmqRecvFrame(zmq.socket, msg, ZMQ_DONTWAIT, hasMore))
                {
                    printServerMessage(msg);
                }
            }

            // 2. Ввод пользователя с клавиатуры
            if (items[0].revents & (ZMQ_POLLIN | ZMQ_POLLERR))
            {
                char buf[1024];
                ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
                if (n == -1)
                {
                    if (errno == EINTR)
                        continue;
                    break;
                }
                if (n == 0)
                {
                    // EOF (Ctrl+D)
                    if (!inputBuffer.empty())
                        handleUserLine(zmq.socket, inputBuffer);
                    zmqSendFrame(zmq.socket, "QUIT", 0);
                    break;
                }

                inputBuffer.append(buf, static_cast<size_t>(n));
                size_t pos = 0;
                while ((pos = inputBuffer.find('\n')) != std::string::npos)
                {
                    std::string line = inputBuffer.substr(0, pos);
                    if (!line.empty() && line.back() == '\r')
                        line.pop_back();
                    inputBuffer.erase(0, pos + 1);
                    if (!handleUserLine(zmq.socket, line))
                    {
                        running = false;
                        break;
                    }
                }
            }
        }

        return 0;
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "Критическая ошибка клиента: %s\n", e.what());
        return 1;
    }
    catch (...)
    {
        std::fprintf(stderr, "Неизвестная критическая ошибка клиента\n");
        return 1;
    }
}
