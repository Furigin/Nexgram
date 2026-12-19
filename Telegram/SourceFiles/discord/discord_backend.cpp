// Discord-чаты в AyuGram (форк). См. discord_backend.h.
#include "discord/discord_backend.h"

#include "discord/discord_chats.h"
#include "discord/discord_guard.h"

#include "settings.h" // cWorkingDir()

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>

namespace Discord {
namespace {

constexpr auto kProtocolVersion = 1;
constexpr auto kConfigFileName = "discord.json";

// Длинные строки (история с сотнями сообщений) в лог целиком не пишем.
constexpr auto kLogPreviewLength = 300;

Backend *Created = nullptr;

[[nodiscard]] QString Preview(const QByteArray &line) {
	const auto text = QString::fromUtf8(line);
	return (text.size() > kLogPreviewLength)
		? (text.left(kLogPreviewLength) + u"..."_q)
		: text;
}

} // namespace

Backend &Backend::Instance() {
	if (!Created) {
		// Родитель — приложение: бэкенд закроется раньше, чем умрёт QApplication.
		Created = new Backend(QCoreApplication::instance());
	}
	return *Created;
}

Backend::Backend(QObject *parent) : QObject(parent) {
}

Backend::~Backend() {
	Created = nullptr;
	if (_process && _process->state() != QProcess::NotRunning) {
		// Закрываем stdin — бэкенд сам видит это и завершается.
		_process->closeWriteChannel();
		if (!_process->waitForFinished(2000)) {
			LOG(("Discord: backend did not exit in time, killing."));
			_process->kill();
			_process->waitForFinished(1000);
		}
	}
}

void Backend::start() {
	if (_process) {
		return;
	}
	const auto path = cWorkingDir() + kConfigFileName;
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		LOG(("Discord: no %1, Discord chats are disabled.").arg(path));
		return;
	}
	auto error = QJsonParseError();
	const auto config = QJsonDocument::fromJson(file.readAll(), &error).object();
	if (error.error != QJsonParseError::NoError) {
		LOG(("Discord: bad %1: %2").arg(path, error.errorString()));
		return;
	}
	if (!config.value(u"enabled"_q).toBool(true)) {
		LOG(("Discord: disabled in %1.").arg(path));
		return;
	}
	const auto python = config.value(u"python"_q).toString(u"python"_q);
	const auto script = config.value(u"script"_q).toString();
	if (script.isEmpty() || !QFile::exists(script)) {
		LOG(("Discord: script not found: '%1'.").arg(script));
		return;
	}
	auto arguments = QStringList{ u"-u"_q, script }; // -u: stdout без буферизации
	for (const auto &arg : config.value(u"args"_q).toArray()) {
		arguments.push_back(arg.toString());
	}

	_process = new QProcess(this);
	connect(_process, &QProcess::readyReadStandardOutput, this, [=] {
		readStdout();
	});
	connect(_process, &QProcess::readyReadStandardError, this, [=] {
		readStderr();
	});
	connect(_process, &QProcess::finished, this, [=](
			int exitCode,
			QProcess::ExitStatus status) {
		processFinished(exitCode, status);
	});
	connect(_process, &QProcess::errorOccurred, this, [=](
			QProcess::ProcessError processError) {
		LOG(("Discord: backend process error %1 (%2)."
			).arg(int(processError)
			).arg(_process->errorString()));
	});

	LOG(("Discord: starting backend: %1 %2"
		).arg(python, arguments.join(' ')));
	_process->start(python, arguments);

	// Первое сообщение протокола — приветствие. Ответ "ready" придёт,
	// когда бэкенд подключится к Discord (или сразу в тестовом режиме).
	send(QJsonObject{
		{ u"type"_q, u"hello"_q },
		{ u"version"_q, kProtocolVersion },
	});
}

bool Backend::running() const {
	return _process && (_process->state() != QProcess::NotRunning);
}

void Backend::send(const QJsonObject &message) {
	if (!_process) {
		return;
	}
	auto line = QJsonDocument(message).toJson(QJsonDocument::Compact);
	line.append('\n');
	_process->write(line);
}

rpl::producer<QJsonObject> Backend::messages() const {
	return _messages.events();
}

rpl::producer<bool> Backend::readyValue() const {
	return _ready.value();
}

std::optional<QJsonObject> Backend::lastChats() const {
	return _lastChats;
}

void Backend::readStdout() {
	_stdoutBuffer.append(_process->readAllStandardOutput());
	auto start = 0;
	while (true) {
		const auto end = _stdoutBuffer.indexOf('\n', start);
		if (end < 0) {
			break;
		}
		const auto line = _stdoutBuffer.mid(start, end - start).trimmed();
		start = end + 1;
		if (!line.isEmpty()) {
			handleLine(line);
		}
	}
	_stdoutBuffer.remove(0, start);
}

void Backend::readStderr() {
	// Логи бэкенда дублируем в log.txt AyuGram — удобно смотреть в одном месте.
	_stderrBuffer.append(_process->readAllStandardError());
	auto start = 0;
	while (true) {
		const auto end = _stderrBuffer.indexOf('\n', start);
		if (end < 0) {
			break;
		}
		const auto line = _stderrBuffer.mid(start, end - start).trimmed();
		start = end + 1;
		if (!line.isEmpty()) {
			LOG(("Discord backend: %1").arg(Preview(line)));
		}
	}
	_stderrBuffer.remove(0, start);
}

void Backend::handleLine(const QByteArray &line) {
	auto error = QJsonParseError();
	const auto document = QJsonDocument::fromJson(line, &error);
	if (error.error != QJsonParseError::NoError || !document.isObject()) {
		LOG(("Discord: bad line from backend: %1").arg(Preview(line)));
		return;
	}
	const auto message = document.object();
	const auto type = message.value(u"type"_q).toString();
	LOG(("Discord: <- %1").arg(Preview(line)));

	if (type == u"ready"_q) {
		const auto version = message.value(u"version"_q).toInt();
		if (version != kProtocolVersion) {
			LOG(("Discord: protocol version mismatch: backend %1, client %2."
				).arg(version
				).arg(kProtocolVersion));
		}
		_ready = true;
	} else if (type == u"chats"_q) {
		_lastChats = message;
	}
	_messages.fire_copy(message);
}

void Backend::processFinished(int exitCode, QProcess::ExitStatus status) {
	LOG(("Discord: backend finished, code %1, %2."
		).arg(exitCode
		).arg(status == QProcess::NormalExit ? "normal" : "crashed"));
	_ready = false;
	_lastChats = std::nullopt;
}

// Самопроверка предохранителя: настоящий сериализованный запрос с фейковым
// собеседником должен распознаваться, а с обычным — нет. Если формат
// сериализации в новой версии Telegram поменяется, это будет видно в логе.
void SelfTestGuard() {
	const auto serialize = [](uint64 userId, uint64 accessHash) {
		auto buffer = mtpBuffer();
		MTPusers_GetFullUser(MTP_inputUser(
			MTP_long(userId),
			MTP_long(accessHash))).write(buffer);
		return buffer;
	};
	const auto fake = serialize(FakeUserId(7), kMagicAccessHash);
	const auto real = serialize(123456789ULL, 0x1122334455667788ULL);
	const auto ok = ContainsFakePeer(fake) && !ContainsFakePeer(real);
	LOG(("Discord Guard: self-test %1.").arg(ok ? "passed" : "FAILED"));
}

void Start() {
	SelfTestGuard();
	Backend::Instance().start();
	AttachToSessions();
}

} // namespace Discord
