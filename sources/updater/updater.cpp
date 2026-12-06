/*
	Copyright 2006-2026 The QElectroTech Team
	This file is part of QElectroTech.

	QElectroTech is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 2 of the License, or
	(at your option) any later version.

	QElectroTech is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with QElectroTech.  If not, see <http://www.gnu.org/licenses/>.
*/
#include "updater.h"

#include "../qetapp.h"
#include "../qetproject.h"
#include "qet_update_config.h"

#include <QApplication>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkReply>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTextBrowser>
#include <QVBoxLayout>

namespace {
	const char *kCheckAtStart = "updates/check_at_start";
	const char *kSkippedBuild = "updates/skipped_build";

	QNetworkRequest request(const QUrl &url)
	{
		QNetworkRequest r(url);
		r.setRawHeader("Accept", "application/vnd.github+json");
		r.setRawHeader("User-Agent", "QElectroTech-updater");
		r.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
			       QNetworkRequest::NoLessSafeRedirectPolicy);
		r.setTransferTimeout(30000);
		return r;
	}

		/// what the helper replaces, for a package of kind @p kind
	struct Target
	{
		QString path;		///< folder (zip) or file
		QString why;		///< not possible: why
	};

	bool writable(const QString &dir)
	{
		QTemporaryFile probe(dir + QStringLiteral("/.qet-update-XXXXXX"));
		return probe.open();
	}

	Target installTarget(const UpdateRelease::Package &p)
	{
		Target t;
			// tests and unusual installations
		t.path = qEnvironmentVariable("QET_UPDATE_TARGET");
		if (t.path.isEmpty()) {
			if (p.kind == QLatin1String("zip")) {
					// the folder holding the program at p.executable
					// ("bin/QElectroTech.exe": the folder above bin)
				QDir dir(QCoreApplication::applicationDirPath());
				const int depth = QDir::cleanPath(p.executable).count(QLatin1Char('/'));
				for (int i = 0; i < depth; ++i) dir.cdUp();
				t.path = dir.absolutePath();
				if (QFileInfo(dir.filePath(p.executable)).canonicalFilePath()
				    != QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath()) {
					t.why = QObject::tr("This QElectroTech is not laid out as the package (%1).")
						.arg(p.executable);
					return t;
				}
			} else {
				t.path = qEnvironmentVariable("APPIMAGE");
				if (t.path.isEmpty()) {
					t.why = QObject::tr("This QElectroTech was not started from an AppImage.");
					return t;
				}
			}
		}
		const QFileInfo fi(t.path);
		const QString parent = fi.absolutePath();
		if (!fi.exists()) t.why = QObject::tr("%1 does not exist.").arg(t.path);
		else if (!writable(parent) || (fi.isDir() && !writable(t.path)))
			t.why = QObject::tr("You may not write to %1.").arg(QDir::toNativeSeparators(parent));
		return t;
	}

	QString helperName()
	{
#ifdef Q_OS_WIN
		return QStringLiteral("qet-updater.exe");
#else
		return QStringLiteral("qet-updater");
#endif
	}
}

Updater &Updater::instance()
{
	static Updater *u = new Updater;
	return *u;
}

QString Updater::repository() { return QStringLiteral(QET_UPDATE_REPOSITORY); }
int Updater::build() { return QET_UPDATE_BUILD; }
bool Updater::available() { return !repository().isEmpty(); }

bool Updater::checkAtStart()
{
	return available() && QSettings().value(QLatin1String(kCheckAtStart), true).toBool();
}

void Updater::setCheckAtStart(bool on)
{
	QSettings().setValue(QLatin1String(kCheckAtStart), on);
}

QString Updater::workDir()
{
	return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/updater");
}

QUrl Updater::apiUrl() const
{
		// QET_UPDATE_API: another server speaking GitHub's API (tests)
	QString base = qEnvironmentVariable("QET_UPDATE_API", QStringLiteral("https://api.github.com"));
	return QUrl(base + QStringLiteral("/repos/%1/releases?per_page=30").arg(repository()));
}

void Updater::startup(QWidget *parent)
{
		// test runs and unattended use: no question at start
	if (!available() || qEnvironmentVariableIsSet("QET_NO_UPDATE_CHECK")) return;
	showLastResult(parent);
	if (checkAtStart()) check(parent, true);
}

void Updater::showLastResult(QWidget *parent)
{
	QFile f(workDir() + QStringLiteral("/last-result.json"));
	if (!f.open(QIODevice::ReadOnly)) return;
	const QJsonObject r = QJsonDocument::fromJson(f.readAll()).object();
	f.close();
	f.remove();
	if (r.value(QStringLiteral("ok")).toBool()) {
		QMessageBox::information(parent, tr("Update"),
			tr("QElectroTech was updated to build %1.").arg(r.value(QStringLiteral("build")).toString()));
	} else {
		QMessageBox::warning(parent, tr("Update"),
			(r.value(QStringLiteral("rolledBack")).toBool()
			 ? tr("The update to build %1 failed; the previous version was put back.")
			 : tr("The update to build %1 failed."))
				.arg(r.value(QStringLiteral("build")).toString())
			+ QStringLiteral("\n\n") + r.value(QStringLiteral("message")).toString());
	}
}

void Updater::check(QWidget *parent, bool quiet)
{
	if (!available() || m_busy) return;
	m_busy = true;
	QPointer<QWidget> owner(parent);
	auto done = [this, owner, quiet](const UpdateRelease &release, const QString &error) {
		m_busy = false;
		emit checked(release, error);
		if (!error.isEmpty()) {
			if (!quiet) QMessageBox::warning(owner, tr("Updates"), tr("No update information: %1").arg(error));
			return;
		}
		if (!release.isNewerThan(build())) {
			if (!quiet) QMessageBox::information(owner, tr("Updates"),
				tr("This QElectroTech (build %1) is up to date.").arg(build()));
			return;
		}
		if (quiet && QSettings().value(QLatin1String(kSkippedBuild)).toInt() == release.build) return;
		offer(release, owner);
	};

	QNetworkReply *reply = m_net.get(request(apiUrl()));
	connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError) { done(UpdateRelease(), reply->errorString()); return; }
			// the newest published build: other releases of the
			// repository (nightlies, drafts) are left aside
		const QJsonObject release = UpdateRelease::newestBuild(QJsonDocument::fromJson(reply->readAll()).array());
		const QUrl manifest = UpdateRelease::assetUrl(release, QStringLiteral("qet-update.json"));
		if (!manifest.isValid() || manifest.isEmpty()) {
			done(UpdateRelease(), tr("no published build with qet-update.json"));
			return;
		}
		QNetworkReply *m = m_net.get(request(manifest));
		connect(m, &QNetworkReply::finished, this, [m, release, done]() {
			m->deleteLater();
			if (m->error() != QNetworkReply::NoError) { done(UpdateRelease(), m->errorString()); return; }
			QString error;
			const UpdateRelease r = UpdateRelease::parse(release, QJsonDocument::fromJson(m->readAll()).object(),
								     repository(), &error);
			done(r, error);
		});
	});
}

void Updater::offer(const UpdateRelease &release, QWidget *parent)
{
	QDialog dialog(parent);
	dialog.setWindowTitle(tr("Update available"));
	auto *layout = new QVBoxLayout(&dialog);
	layout->addWidget(new QLabel(tr("QElectroTech build %1 (%2) is available. Installed: build %3.")
				     .arg(release.build).arg(release.version.isEmpty() ? release.tag : release.version)
				     .arg(build()), &dialog));
	auto *notes = new QTextBrowser(&dialog);
	notes->setOpenExternalLinks(true);
	notes->setMarkdown(release.notes.isEmpty() ? tr("No description of the changes.") : release.notes);
	notes->setMinimumSize(520, 260);
	layout->addWidget(notes);
	const UpdateRelease::Package *p = release.package();
	const Target target = p ? installTarget(*p) : Target();
	QString blocked;
	if (!p) blocked = tr("There is no package of this build for this computer (%1).").arg(UpdateRelease::platformKey());
	else if (!target.why.isEmpty()) blocked = target.why;
	if (!blocked.isEmpty()) {
		auto *why = new QLabel(blocked + QLatin1Char(' ') + tr("You can download it from the release page."), &dialog);
		why->setWordWrap(true);
		layout->addWidget(why);
	}
	auto *at_start = new QCheckBox(tr("Check for updates at start"), &dialog);
	at_start->setChecked(checkAtStart());
	layout->addWidget(at_start);
	auto *buttons = new QDialogButtonBox(&dialog);
	QPushButton *install = blocked.isEmpty() ? buttons->addButton(tr("Install now"), QDialogButtonBox::AcceptRole)
						 : buttons->addButton(tr("Open the release page"), QDialogButtonBox::AcceptRole);
	QPushButton *skip = buttons->addButton(tr("Skip this build"), QDialogButtonBox::RejectRole);
	buttons->addButton(tr("Later"), QDialogButtonBox::RejectRole);
	QAbstractButton *clicked = nullptr;
	connect(buttons, &QDialogButtonBox::clicked, &dialog, [&](QAbstractButton *b) {
		clicked = b;
		if (b == install) dialog.accept(); else dialog.reject();
	});
	layout->addWidget(buttons);
	dialog.exec();
	setCheckAtStart(at_start->isChecked());
	if (clicked == skip) { QSettings().setValue(QLatin1String(kSkippedBuild), release.build); return; }
	if (clicked != install) return;
	if (!blocked.isEmpty()) { QDesktopServices::openUrl(release.page); return; }
	download(release, parent);
}

void Updater::download(const UpdateRelease &release, QWidget *parent)
{
	const UpdateRelease::Package p = *release.package();
	QDir().mkpath(workDir());
	const QString path = workDir() + QLatin1Char('/') + QFileInfo(p.file).fileName();
	auto *file = new QFile(path + QStringLiteral(".part"), this);
	if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		QMessageBox::warning(parent, tr("Update"), tr("Cannot write %1.").arg(file->fileName()));
		delete file;
		return;
	}
	auto *hash = new QCryptographicHash(QCryptographicHash::Sha256);
	auto *progress = new QProgressDialog(tr("Downloading build %1…").arg(release.build), tr("Cancel"),
					     0, int(qMin<qint64>(p.size, INT_MAX)), parent);
	progress->setWindowModality(Qt::WindowModal);
	progress->setMinimumDuration(0);
	QNetworkRequest r = request(p.url);
	r.setRawHeader("Accept", "application/octet-stream");
	r.setTransferTimeout(120000);
	QNetworkReply *reply = m_net.get(r);
	m_busy = true;
	connect(progress, &QProgressDialog::canceled, reply, &QNetworkReply::abort);
	connect(reply, &QNetworkReply::readyRead, this, [reply, file, hash]() {
		const QByteArray chunk = reply->readAll();
		hash->addData(chunk);
		file->write(chunk);
	});
	connect(reply, &QNetworkReply::downloadProgress, progress, [progress](qint64 got, qint64) {
		progress->setValue(int(qMin<qint64>(got, INT_MAX)));
	});
	QPointer<QWidget> owner(parent);
	connect(reply, &QNetworkReply::finished, this, [=]() {
		m_busy = false;
		const QByteArray rest = reply->readAll();
		hash->addData(rest);
		file->write(rest);
		file->close();
		const QString got = QString::fromLatin1(hash->result().toHex());
		const qint64 size = file->size();
		delete hash;
		progress->deleteLater();
		reply->deleteLater();
		QString why;
		if (reply->error() == QNetworkReply::OperationCanceledError) why = tr("cancelled");
		else if (reply->error() != QNetworkReply::NoError) why = reply->errorString();
		else if (size != p.size) why = tr("the download has %1 bytes instead of %2").arg(size).arg(p.size);
		else if (got != p.sha256) why = tr("the download is damaged (SHA-256 does not match)");
		if (why.isEmpty()) {
			QFile::remove(path);
			if (!file->rename(path)) why = tr("cannot rename %1").arg(file->fileName());
		}
		if (!why.isEmpty()) {
			file->remove();
			file->deleteLater();
			if (reply->error() != QNetworkReply::OperationCanceledError)
				QMessageBox::warning(owner, tr("Update"), tr("The update was not installed: %1").arg(why));
			return;
		}
		file->deleteLater();
			// the projects open now, opened again by the new version;
			// modified ones: QElectroTech asks to save them
		QStringList projects;
		for (QETProject *project : QETApp::registeredProjects())
			if (!project->filePath().isEmpty()) projects << project->filePath();
		if (!QETApp::instance()->closeEveryEditor()) {
			QMessageBox::information(owner, tr("Update"),
				tr("The update was not installed: projects are still open. It is installed the next time you choose it."));
			return;
		}
		if (!startHelper(release, path, projects, &why)) {
			QMessageBox::warning(nullptr, tr("Update"), tr("The update could not be started: %1").arg(why));
			return;
		}
		qApp->quit();
	});
}

bool Updater::startHelper(const UpdateRelease &release, const QString &package,
			  const QStringList &projects, QString *why)
{
	const UpdateRelease::Package p = *release.package();
	const Target target = installTarget(p);
	if (!target.why.isEmpty()) { *why = target.why; return false; }
		// run from a copy: the program's own folder (or AppImage) is
		// what gets replaced
	const QString helper = QCoreApplication::applicationDirPath() + QLatin1Char('/') + helperName();
	const QString copy = workDir() + QLatin1Char('/') + helperName();
	QFile::remove(copy);
	if (!QFile::copy(helper, copy)) { *why = tr("no %1 next to QElectroTech").arg(helperName()); return false; }
	QFile(copy).setPermissions(QFile(copy).permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser);
	QStringList args{
		QStringLiteral("--pid"), QString::number(QCoreApplication::applicationPid()),
		QStringLiteral("--kind"), p.kind,
		QStringLiteral("--package"), package,
		QStringLiteral("--target"), target.path,
		QStringLiteral("--result"), workDir() + QStringLiteral("/last-result.json"),
		QStringLiteral("--build"), QString::number(release.build)};
	if (p.kind == QLatin1String("zip")) args << QStringLiteral("--executable") << p.executable;
	args << QStringLiteral("--") << projects;
		// detached, without QElectroTech's output channels: whoever
		// started QElectroTech sees it end and does not wait for the
		// helper
	QProcess helper_process;
	helper_process.setProgram(copy);
	helper_process.setArguments(args);
	helper_process.setWorkingDirectory(workDir());
	helper_process.setStandardInputFile(QProcess::nullDevice());
	helper_process.setStandardOutputFile(workDir() + QStringLiteral("/helper.log"));
	helper_process.setStandardErrorFile(workDir() + QStringLiteral("/helper.log"), QIODevice::Append);
	if (!helper_process.startDetached()) { *why = tr("cannot start %1").arg(copy); return false; }
	return true;
}
