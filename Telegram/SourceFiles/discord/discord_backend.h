// Discord-чаты в AyuGram (форк).
//
// Запуск Python-бэкенда (discord_backend.py) и обмен с ним сообщениями.
// Бэкенд — дочерний процесс, общаемся через его stdin/stdout:
// одна строка JSON = одно сообщение. Протокол: docs/fork-design.md.
//
// Где взять Python и скрипт — написано в discord.json рядом с tdata:
// {
//   "enabled": true,
//   "python": "C:/Users/.../priject/.venv/Scripts/python.exe",
//   "script": "C:/Users/.../priject/discord_backend.py",
//   "args": ["--fake"]
// }
// Нет discord.json — ищем готовый бэкенд рядом с Nexgram:
//   <папка Nexgram>/nexgram_backend/nexgram_backend.exe
// Данные бэкенда (токен, нумерация чатов, кэш) — в tdata/discord.
// "enabled": false в discord.json — форк работает как обычный AyuGram.
#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <QtCore/QProcess>

namespace Discord {

class Backend final : public QObject {
public:
	// Единственный экземпляр (живёт, пока живёт приложение).
	[[nodiscard]] static Backend &Instance();

	// Прочитать discord.json и запустить бэкенд. Вызывается один раз при старте.
	void start();

	[[nodiscard]] bool running() const;

	// Отправить сообщение бэкенду (одна строка JSON).
	void send(const QJsonObject &message);

	// Все сообщения от бэкенда.
	[[nodiscard]] rpl::producer<QJsonObject> messages() const;

	// Бэкенд готов (пришёл "ready") — с этого момента можно слать запросы.
	[[nodiscard]] rpl::producer<bool> readyValue() const;

	// Последний присланный список чатов. Он может прийти раньше, чем
	// пользователь войдёт в аккаунт, поэтому запоминаем его.
	[[nodiscard]] std::optional<QJsonObject> lastChats() const;

	// Состояние аккаунта Discord: {"state": logged_in|connecting|logged_out, "name"}.
	[[nodiscard]] rpl::variable<QJsonObject> &accountValue();

private:
	explicit Backend(QObject *parent);
	~Backend();

	void readStdout();
	void readStderr();
	void handleLine(const QByteArray &line);
	void processFinished(int exitCode, QProcess::ExitStatus status);

	QProcess *_process = nullptr;
	QByteArray _stdoutBuffer;
	QByteArray _stderrBuffer;
	rpl::event_stream<QJsonObject> _messages;
	rpl::variable<bool> _ready = false;
	std::optional<QJsonObject> _lastChats;
	rpl::variable<QJsonObject> _account;

};

// Точка входа из AyuInfra::init().
void Start();

} // namespace Discord
