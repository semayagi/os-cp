// Сервер игры «Быки и коровы» (курсовой проект, вариант 10).
//
// Архитектура:
//   Один сокет ZMQ_ROUTER принимает сообщения от всех клиентов (ZMQ_DEALER).
//   ZeroMQ автоматически добавляет к каждому входящему сообщению первый кадр —
//   уникальный идентификатор клиента (identity). По нему сервер может в любой
//   момент отправить уведомление конкретному игроку или всей комнате.
//
// Использование:
//   ./server [адрес]     (по умолчанию tcp://*:5555)

#include "protocol.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <exception>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>
#include <zmq.h>

namespace
{

volatile sig_atomic_t gStop = 0;

void handleSignal(int)
{
    gStop = 1;
}

struct Player
{
    std::string id;       // ZeroMQ routing identity
    std::string name;     // отображаемое имя игрока
    std::string gameName; // имя текущей игры (пусто, если в лобби)
    int attempts = 0;     // число попыток в текущей игре
};

struct Game
{
    std::string name;
    int maxPlayers = 1;
    bool started = false;
    std::string secret;
    std::vector<std::string> playerIds; // identity подключённых игроков
};

class GameServer
{
public:
    explicit GameServer(void *routerSocket)
        : router_(routerSocket), rng_(std::random_device{}())
    {
    }

    void handleMessage(const std::string &clientId, const std::string &payload)
    {
        // Регистрируем клиента при первом сообщении, если его ещё нет.
        if (players_.find(clientId) == players_.end())
        {
            Player p;
            p.id = clientId;
            p.name = "Игрок_" + std::to_string(nextPlayerNum_++);
            players_[clientId] = p;
        }

        std::istringstream in(payload);
        std::string cmd;
        if (!(in >> cmd))
        {
            sendErr(clientId, "Пустая команда");
            return;
        }

        if (cmd == "LOGIN")
        {
            std::string name;
            if (!(in >> name))
            {
                sendErr(clientId, "Укажите имя игрока");
                return;
            }
            players_[clientId].name = name;
            std::cout << "[server] Подключился игрок: " << name << "\n";
            sendOk(clientId, "Добро пожаловать, " + name + "!");
        }
        else if (cmd == "CREATE")
        {
            std::string gameName, maxPlayersStr;
            int maxPlayers = 0;
            if (!(in >> gameName >> maxPlayersStr) || !parseInt(maxPlayersStr, maxPlayers))
            {
                sendErr(clientId, "Формат: create <имя_игры> <кол-во_игроков>");
                return;
            }
            cmdCreate(clientId, gameName, maxPlayers);
        }
        else if (cmd == "JOIN")
        {
            std::string gameName;
            if (!(in >> gameName))
            {
                sendErr(clientId, "Формат: join <имя_игры>");
                return;
            }
            cmdJoin(clientId, gameName);
        }
        else if (cmd == "FIND")
        {
            cmdFind(clientId);
        }
        else if (cmd == "LIST")
        {
            cmdList(clientId);
        }
        else if (cmd == "GUESS")
        {
            std::string guess;
            if (!(in >> guess))
            {
                sendErr(clientId, "Формат: guess <4_уникальные_цифры>");
                return;
            }
            cmdGuess(clientId, guess);
        }
        else if (cmd == "LEAVE")
        {
            cmdLeave(clientId, true);
        }
        else if (cmd == "QUIT")
        {
            cmdLeave(clientId, false);
            std::cout << "[server] Игрок отключился: " << players_[clientId].name << "\n";
            players_.erase(clientId);
        }
        else
        {
            sendErr(clientId, "Неизвестная команда: " + cmd);
        }
    }

private:
    void sendOk(const std::string &clientId, const std::string &text)
    {
        routerSend(router_, clientId, "OK " + text);
    }

    void sendErr(const std::string &clientId, const std::string &text)
    {
        routerSend(router_, clientId, "ERR " + text);
    }

    void sendEvent(const std::string &clientId, const std::string &text)
    {
        routerSend(router_, clientId, "EVENT " + text);
    }

    void broadcastGame(const Game &game, const std::string &text, const std::string &excludeId = "")
    {
        for (const std::string &pid : game.playerIds)
        {
            if (pid != excludeId)
                sendEvent(pid, text);
        }
    }

    void cmdCreate(const std::string &clientId, const std::string &gameName, int maxPlayers)
    {
        Player &player = players_[clientId];
        if (!player.gameName.empty())
        {
            sendErr(clientId, "Вы уже в игре '" + player.gameName + "'. Сначала выйдите (leave).");
            return;
        }
        if (maxPlayers < 1 || maxPlayers > kMaxPlayersLimit)
        {
            sendErr(clientId, "Количество игроков должно быть от 1 до " + std::to_string(kMaxPlayersLimit));
            return;
        }
        if (games_.find(gameName) != games_.end())
        {
            sendErr(clientId, "Игра с именем '" + gameName + "' уже существует");
            return;
        }

        Game game;
        game.name = gameName;
        game.maxPlayers = maxPlayers;
        game.started = false;
        game.playerIds.push_back(clientId);

        games_[gameName] = game;
        gameOrder_.push_back(gameName);

        player.gameName = gameName;
        player.attempts = 0;

        std::cout << "[server] Создана игра '" << gameName << "' (игроков: 1/" << maxPlayers
                  << ") игроком " << player.name << "\n";

        sendOk(clientId, "Игра '" + gameName + "' создана (1/" + std::to_string(maxPlayers) + ").");
        tryStartGame(games_[gameName]);
    }

    void cmdJoin(const std::string &clientId, const std::string &gameName)
    {
        Player &player = players_[clientId];
        if (!player.gameName.empty())
        {
            sendErr(clientId, "Вы уже в игре '" + player.gameName + "'. Сначала выйдите (leave).");
            return;
        }

        auto it = games_.find(gameName);
        if (it == games_.end())
        {
            sendErr(clientId, "Игра '" + gameName + "' не найдена");
            return;
        }

        Game &game = it->second;
        if (game.started)
        {
            sendErr(clientId, "Игра '" + gameName + "' уже началась");
            return;
        }
        if (static_cast<int>(game.playerIds.size()) >= game.maxPlayers)
        {
            sendErr(clientId, "В игре '" + gameName + "' нет свободных мест");
            return;
        }

        joinPlayerToGame(player, game);
    }

    // Функция поиска игры (требование варианта 10):
    // игрок не указывает имя, сервер сам находит первую ожидающую игру со свободными местами.
    void cmdFind(const std::string &clientId)
    {
        Player &player = players_[clientId];
        if (!player.gameName.empty())
        {
            sendErr(clientId, "Вы уже в игре '" + player.gameName + "'. Сначала выйдите (leave).");
            return;
        }

        for (const std::string &name : gameOrder_)
        {
            auto it = games_.find(name);
            if (it == games_.end())
                continue;
            Game &game = it->second;
            if (!game.started && static_cast<int>(game.playerIds.size()) < game.maxPlayers)
            {
                joinPlayerToGame(player, game);
                return;
            }
        }

        sendErr(clientId, "Свободных игр не найдено. Создайте игру: create <имя> <кол-во_игроков>");
    }

    void joinPlayerToGame(Player &player, Game &game)
    {
        game.playerIds.push_back(player.id);
        player.gameName = game.name;
        player.attempts = 0;

        std::string countInfo = std::to_string(game.playerIds.size()) + "/" + std::to_string(game.maxPlayers);
        std::cout << "[server] Игрок " << player.name << " вошёл в игру '" << game.name
                  << "' (" << countInfo << ")\n";

        sendOk(player.id, "Вы присоединились к игре '" + game.name + "' (" + countInfo + ").");
        broadcastGame(game, "Игрок " + player.name + " присоединился (" + countInfo + ").", player.id);

        tryStartGame(game);
    }

    void tryStartGame(Game &game)
    {
        if (static_cast<int>(game.playerIds.size()) < game.maxPlayers)
            return;

        game.started = true;
        game.secret = generateSecret(rng_);
        std::cout << "[server] Игра '" << game.name << "' началась! Загадано: " << game.secret << "\n";

        broadcastGame(game,
                      "=== Игра '" + game.name + "' началась! Загадано 4-значное число с разными цифрами. "
                      "Кто первый угадает — победил! Введите 4 цифры. ===");
    }

    void cmdList(const std::string &clientId)
    {
        if (games_.empty())
        {
            sendOk(clientId, "Активных игр сейчас нет.");
            return;
        }

        std::ostringstream out;
        out << "Список игр:";
        for (const std::string &name : gameOrder_)
        {
            auto it = games_.find(name);
            if (it == games_.end())
                continue;
            const Game &g = it->second;
            out << "\n  - " << g.name
                << " (" << g.playerIds.size() << "/" << g.maxPlayers << ", "
                << (g.started ? "идёт игра" : "ожидание игроков") << ")";
        }
        sendOk(clientId, out.str());
    }

    void cmdGuess(const std::string &clientId, const std::string &guess)
    {
        Player &player = players_[clientId];
        if (player.gameName.empty())
        {
            sendErr(clientId, "Вы не находитесь в игре. Используйте create, join или find.");
            return;
        }

        auto it = games_.find(player.gameName);
        if (it == games_.end())
        {
            player.gameName.clear();
            sendErr(clientId, "Игра уже завершена");
            return;
        }

        Game &game = it->second;
        if (!game.started)
        {
            sendErr(clientId, "Игра ещё не началась, ждём остальных игроков (" +
                                  std::to_string(game.playerIds.size()) + "/" +
                                  std::to_string(game.maxPlayers) + ")");
            return;
        }

        if (!isValidGuess(guess))
        {
            sendErr(clientId, "Введите 4 неповторяющиеся цифры (например, 1234 или 0489)");
            return;
        }

        player.attempts++;
        auto [bulls, cows] = countBullsAndCows(game.secret, guess);

        std::string resultMsg = "[" + player.name + "] " + guess +
                                " -> быков: " + std::to_string(bulls) +
                                ", коров: " + std::to_string(cows) +
                                " (попытка #" + std::to_string(player.attempts) + ")";

        sendOk(clientId, resultMsg);
        broadcastGame(game, resultMsg, clientId);

        if (bulls == kSecretLength)
        {
            std::cout << "[server] В игре '" << game.name << "' победил " << player.name
                      << " за " << player.attempts << " попыток!\n";

            broadcastGame(game,
                          "=== ПОБЕДА! Игрок " + player.name + " угадал число " + game.secret +
                          " за " + std::to_string(player.attempts) +
                          " попыток! Игра окончена, вы вернулись в лобби. ===");

            // Возвращаем всех игроков комнаты в лобби и удаляем завершённую игру.
            std::string finishedName = game.name;
            for (const std::string &pid : game.playerIds)
            {
                auto pit = players_.find(pid);
                if (pit != players_.end())
                {
                    pit->second.gameName.clear();
                    pit->second.attempts = 0;
                }
            }
            eraseGame(finishedName);
        }
    }

    void cmdLeave(const std::string &clientId, bool sendConfirmation)
    {
        Player &player = players_[clientId];
        if (player.gameName.empty())
        {
            if (sendConfirmation)
                sendErr(clientId, "Вы сейчас не в игре");
            return;
        }

        std::string gameName = player.gameName;
        player.gameName.clear();
        player.attempts = 0;

        auto it = games_.find(gameName);
        if (it != games_.end())
        {
            Game &game = it->second;
            auto &pids = game.playerIds;
            pids.erase(std::remove(pids.begin(), pids.end(), clientId), pids.end());

            if (pids.empty())
            {
                std::cout << "[server] Игра '" << gameName << "' удалена (все игроки вышли).\n";
                eraseGame(gameName);
            }
            else
            {
                broadcastGame(game, "Игрок " + player.name + " покинул игру.");
            }
        }

        if (sendConfirmation)
            sendOk(clientId, "Вы вышли из игры '" + gameName + "' в лобби.");
    }

    void eraseGame(const std::string &gameName)
    {
        games_.erase(gameName);
        gameOrder_.erase(std::remove(gameOrder_.begin(), gameOrder_.end(), gameName), gameOrder_.end());
    }

    void *router_ = nullptr;
    std::mt19937 rng_;
    int nextPlayerNum_ = 1;
    std::map<std::string, Player> players_;
    std::map<std::string, Game> games_;
    std::vector<std::string> gameOrder_; // сохраняем порядок создания для честного FIND
};

} // namespace

int main(int argc, char *argv[])
{
    try
    {
        std::cout << std::unitbuf; // сбрасывать буфер сразу, даже при перенаправлении вывода
        const std::string endpoint = (argc >= 2) ? argv[1] : kDefaultServerBind;

        std::signal(SIGINT, handleSignal);
        std::signal(SIGTERM, handleSignal);

        ZmqGuard zmq;
        zmq.context = zmq_ctx_new();
        if (zmq.context == nullptr)
        {
            std::fprintf(stderr, "zmq_ctx_new: %s\n", zmq_strerror(zmq_errno()));
            return 1;
        }

        zmq.socket = zmq_socket(zmq.context, ZMQ_ROUTER);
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

        if (zmq_bind(zmq.socket, endpoint.c_str()) != 0)
        {
            std::fprintf(stderr, "zmq_bind(%s): %s\n", endpoint.c_str(), zmq_strerror(zmq_errno()));
            return 1;
        }

        std::cout << "Сервер «Быки и коровы» запущен на " << endpoint
                  << " (Ctrl+C для остановки)\n";

        GameServer server(zmq.socket);
        zmq_pollitem_t items[] = {{zmq.socket, 0, ZMQ_POLLIN, 0}};

        while (!gStop)
        {
            int rc = zmq_poll(items, 1, 100);
            if (rc == -1)
            {
                if (zmq_errno() == EINTR)
                    continue;
                std::fprintf(stderr, "zmq_poll: %s\n", zmq_strerror(zmq_errno()));
                break;
            }
            if (rc == 0)
                continue;

            if (items[0].revents & ZMQ_POLLIN)
            {
                std::string clientId;
                bool hasMore = false;
                if (!zmqRecvFrame(zmq.socket, clientId, ZMQ_DONTWAIT, hasMore))
                    continue;

                std::string payload;
                if (hasMore)
                {
                    bool extraMore = false;
                    if (zmqRecvFrame(zmq.socket, payload, ZMQ_DONTWAIT, extraMore))
                    {
                        // Дочитываем лишние кадры, если клиент прислал больше двух.
                        while (extraMore)
                        {
                            std::string dummy;
                            if (!zmqRecvFrame(zmq.socket, dummy, ZMQ_DONTWAIT, extraMore))
                                break;
                        }
                        server.handleMessage(clientId, payload);
                    }
                }
            }
        }

        std::cout << "\nСервер остановлен.\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "Критическая ошибка сервера: %s\n", e.what());
        return 1;
    }
    catch (...)
    {
        std::fprintf(stderr, "Неизвестная критическая ошибка сервера\n");
        return 1;
    }
}
