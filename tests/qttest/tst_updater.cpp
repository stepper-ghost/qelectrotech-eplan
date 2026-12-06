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
// The program updater's release reading (UpdateRelease) and the helper's
// install and rollback (qet_update), without network and without
// QElectroTech running.
#include "updater/helper/updateinstall.h"
#include "updater/updatemanifest.h"
#include "container/qetzip.h"
#include "container/miniz/miniz.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>

namespace {
	const QString kSha(64, QLatin1Char('a'));

	QJsonObject release()
	{
		return QJsonObject{
			{QStringLiteral("tag_name"), QStringLiteral("build-42")},
			{QStringLiteral("html_url"), QStringLiteral("https://github.com/o/r/releases/tag/build-42")},
			{QStringLiteral("body"), QStringLiteral("* fixed things")},
			{QStringLiteral("assets"), QJsonArray{
				QJsonObject{{QStringLiteral("name"), QStringLiteral("qet-update.json")},
					    {QStringLiteral("browser_download_url"), QStringLiteral("https://github.com/o/r/releases/download/build-42/qet-update.json")}},
				QJsonObject{{QStringLiteral("name"), QStringLiteral("qet-win.zip")},
					    {QStringLiteral("browser_download_url"), QStringLiteral("https://github.com/o/r/releases/download/build-42/qet-win.zip")}},
				QJsonObject{{QStringLiteral("name"), QStringLiteral("qet.AppImage")},
					    {QStringLiteral("browser_download_url"), QStringLiteral("https://github.com/o/r/releases/download/build-42/qet.AppImage")}}}}};
	}

	QJsonObject manifest()
	{
		return QJsonObject{
			{QStringLiteral("format"), 1},
			{QStringLiteral("repository"), QStringLiteral("o/r")},
			{QStringLiteral("build"), 42},
			{QStringLiteral("commit"), QStringLiteral("abc")},
			{QStringLiteral("version"), QStringLiteral("0.100.0")},
			{QStringLiteral("packages"), QJsonObject{
				{QStringLiteral("windows-x86_64"), QJsonObject{
					{QStringLiteral("file"), QStringLiteral("qet-win.zip")}, {QStringLiteral("kind"), QStringLiteral("zip")},
					{QStringLiteral("executable"), QStringLiteral("qelectrotech.exe")},
					{QStringLiteral("sha256"), kSha}, {QStringLiteral("size"), 10}}},
				{QStringLiteral("linux-x86_64"), QJsonObject{
					{QStringLiteral("file"), QStringLiteral("qet.AppImage")}, {QStringLiteral("kind"), QStringLiteral("file")},
					{QStringLiteral("sha256"), kSha}, {QStringLiteral("size"), 10}}}}}};
	}

	void write(const QString &path, const QByteArray &data)
	{
		QDir().mkpath(QFileInfo(path).absolutePath());
		QFile f(path);
		QVERIFY(f.open(QIODevice::WriteOnly));
		f.write(data);
	}

	QByteArray read(const QString &path)
	{
		QFile f(path);
		return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
	}

	void zip(const QString &path, const QList<QetZip::Entry> &entries)
	{
		QString error;
		const QByteArray z = QetZip::toBytes(entries, &error);
		QVERIFY2(!z.isEmpty(), qPrintable(error));
		write(path, z);
	}

	qet_update::Plan plan(const QString &kind, const QString &package, const QString &target,
			      const QString &exe = QString())
	{
		qet_update::Plan p;
		p.kind = kind.toStdString();
		p.package = qet_update::fs::u8path(package.toStdString());
		p.target = qet_update::fs::u8path(target.toStdString());
		if (!exe.isEmpty()) p.executable = qet_update::fs::u8path(exe.toStdString());
		return p;
	}
}

class TestUpdater : public QObject
{
	Q_OBJECT
	private slots:
	void readsRelease()
	{
		QString error;
		const UpdateRelease r = UpdateRelease::parse(release(), manifest(), QStringLiteral("O/R"), &error);
		QVERIFY2(r.valid, qPrintable(error));
		QCOMPARE(r.build, 42);
		QCOMPARE(r.notes, QStringLiteral("* fixed things"));
		QCOMPARE(r.page.toString(), QStringLiteral("https://github.com/o/r/releases/tag/build-42"));
		QCOMPARE(r.packages.size(), 2);
		const UpdateRelease::Package win = r.packages.value(QStringLiteral("windows-x86_64"));
		QCOMPARE(win.kind, QStringLiteral("zip"));
		QCOMPARE(win.url.toString(), QStringLiteral("https://github.com/o/r/releases/download/build-42/qet-win.zip"));
		QVERIFY(r.isNewerThan(41));
		QVERIFY(!r.isNewerThan(42));
		QVERIFY(!r.isNewerThan(43));
	}

	void refusesOtherSources()
	{
		QString error;
			// another repository: a release must not move this build
			// to a different code base
		QVERIFY(!UpdateRelease::parse(release(), manifest(), QStringLiteral("qelectrotech/qelectrotech-source-mirror"), &error).valid);
		QVERIFY(error.contains(QStringLiteral("o/r")));
		QVERIFY(!UpdateRelease::parse(release(), manifest(), QString(), &error).valid);

		QJsonObject m = manifest();
		m.insert(QStringLiteral("format"), 2);
		QVERIFY(!UpdateRelease::parse(release(), m, QStringLiteral("o/r"), &error).valid);

		auto withPackage = [](const QString &key, const QString &value) {
			QJsonObject m = manifest();
			QJsonObject packages = m.value(QStringLiteral("packages")).toObject();
			QJsonObject p = packages.value(QStringLiteral("linux-x86_64")).toObject();
			p.insert(key, value);
			packages.insert(QStringLiteral("linux-x86_64"), p);
			m.insert(QStringLiteral("packages"), packages);
			return m;
		};
		QVERIFY(!UpdateRelease::parse(release(), withPackage(QStringLiteral("sha256"), QStringLiteral("xyz")), QStringLiteral("o/r"), &error).valid);
		QVERIFY(!UpdateRelease::parse(release(), withPackage(QStringLiteral("kind"), QStringLiteral("msi")), QStringLiteral("o/r"), &error).valid);
			// a package that is not an asset of the release
		QVERIFY(!UpdateRelease::parse(release(), withPackage(QStringLiteral("file"), QStringLiteral("other.AppImage")), QStringLiteral("o/r"), &error).valid);
		QJsonObject m2 = manifest();
		m2.insert(QStringLiteral("build"), 0);
		QVERIFY(!UpdateRelease::parse(release(), m2, QStringLiteral("o/r"), &error).valid);
	}

	void newestBuild()
	{
		auto rel = [](const QString &tag, bool manifest, bool draft = false, bool pre = false) {
			QJsonArray assets;
			if (manifest)
				assets << QJsonObject{{QStringLiteral("name"), QStringLiteral("qet-update.json")},
						      {QStringLiteral("browser_download_url"), QStringLiteral("https://x/") + tag}};
			return QJsonObject{{QStringLiteral("tag_name"), tag}, {QStringLiteral("draft"), draft},
					   {QStringLiteral("prerelease"), pre}, {QStringLiteral("assets"), assets}};
		};
			// GitHub lists newest first; nightlies, drafts,
			// pre-releases and releases without a manifest are not builds
		const QJsonArray list{rel(QStringLiteral("nightly-qt6"), false), rel(QStringLiteral("build-50"), true, true),
				      rel(QStringLiteral("build-45"), true, false, true), rel(QStringLiteral("build-44"), false),
				      rel(QStringLiteral("build-9"), true), rel(QStringLiteral("build-42"), true),
				      rel(QStringLiteral("nightly"), true)};
		QCOMPARE(UpdateRelease::newestBuild(list).value(QStringLiteral("tag_name")).toString(), QStringLiteral("build-42"));
		QVERIFY(UpdateRelease::newestBuild(QJsonArray{rel(QStringLiteral("nightly-qt6"), true)}).isEmpty());
		QCOMPARE(UpdateRelease::tagBuild(QStringLiteral("build-12430")), 12430);
		QCOMPARE(UpdateRelease::tagBuild(QStringLiteral("build-12x")), 0);
			// a manifest of another build in a release
		QString error;
		QJsonObject m = manifest();
		m.insert(QStringLiteral("build"), 41);
		QVERIFY(!UpdateRelease::parse(release(), m, QStringLiteral("o/r"), &error).valid);
		QVERIFY(error.contains(QStringLiteral("build-42")));
	}

	void platformKey()
	{
		const QString key = UpdateRelease::platformKey();
#if defined(Q_OS_WIN)
		QVERIFY(key.startsWith(QStringLiteral("windows-")));
#elif defined(Q_OS_MACOS)
		QVERIFY(key.startsWith(QStringLiteral("macos-")));
#else
		QVERIFY(key.startsWith(QStringLiteral("linux-")));
#endif
	}

	void installsFolder()
	{
		QTemporaryDir tmp;
		const QString app = tmp.filePath(QStringLiteral("program"));
		write(app + QStringLiteral("/qelectrotech.exe"), "old");
		write(app + QStringLiteral("/gone.dll"), "old");
			// the user's data: elsewhere, never touched
		write(tmp.filePath(QStringLiteral("settings/QElectroTech.conf")), "mine");
		zip(tmp.filePath(QStringLiteral("u.zip")), {
			{QStringLiteral("QET/qelectrotech.exe"), "new"},
			{QStringLiteral("QET/lib/x.dll"), "lib"}});
		std::string error;
		const qet_update::Plan p = plan(QStringLiteral("zip"), tmp.filePath(QStringLiteral("u.zip")), app,
						QStringLiteral("qelectrotech.exe"));
		QVERIFY2(qet_update::install(p, &error), error.c_str());
		QCOMPARE(read(app + QStringLiteral("/qelectrotech.exe")), QByteArray("new"));
		QCOMPARE(read(app + QStringLiteral("/lib/x.dll")), QByteArray("lib"));
		QVERIFY(!QFile::exists(app + QStringLiteral("/gone.dll")));
		QCOMPARE(read(app + QStringLiteral(".old/qelectrotech.exe")), QByteArray("old"));
		QCOMPARE(read(tmp.filePath(QStringLiteral("settings/QElectroTech.conf"))), QByteArray("mine"));
		QVERIFY(!QFile::exists(app + QStringLiteral(".new")));

			// the new version fails: the old one comes back
		QVERIFY2(qet_update::rollback(p, &error), error.c_str());
		QCOMPARE(read(app + QStringLiteral("/qelectrotech.exe")), QByteArray("old"));
		QCOMPARE(read(app + QStringLiteral("/gone.dll")), QByteArray("old"));
		QVERIFY(!QFile::exists(app + QStringLiteral(".failed")));
	}

	void installsFile()
	{
		QTemporaryDir tmp;
		const QString app = tmp.filePath(QStringLiteral("QElectroTech.AppImage"));
		write(app, "old");
		write(tmp.filePath(QStringLiteral("dl/new.AppImage")), "new");
		std::string error;
		const qet_update::Plan p = plan(QStringLiteral("file"), tmp.filePath(QStringLiteral("dl/new.AppImage")), app);
		QVERIFY2(qet_update::install(p, &error), error.c_str());
		QCOMPARE(read(app), QByteArray("new"));
		QCOMPARE(read(app + QStringLiteral(".old")), QByteArray("old"));
#ifndef Q_OS_WIN
		QVERIFY(QFileInfo(app).isExecutable());
#endif
	}

	void leavesTheOldVersionOnBadPackages()
	{
		QTemporaryDir tmp;
		const QString app = tmp.filePath(QStringLiteral("program"));
		write(app + QStringLiteral("/qelectrotech.exe"), "old");
		std::string error;
			// no program in the archive
		zip(tmp.filePath(QStringLiteral("a.zip")), {{QStringLiteral("readme.txt"), "x"}});
		QVERIFY(!qet_update::install(plan(QStringLiteral("zip"), tmp.filePath(QStringLiteral("a.zip")), app,
						  QStringLiteral("qelectrotech.exe")), &error));
		QVERIFY(QString::fromStdString(error).contains(QStringLiteral("qelectrotech.exe")));
			// not a zip
		write(tmp.filePath(QStringLiteral("b.zip")), "garbage");
		QVERIFY(!qet_update::install(plan(QStringLiteral("zip"), tmp.filePath(QStringLiteral("b.zip")), app,
						  QStringLiteral("qelectrotech.exe")), &error));
			// an unknown kind
		QVERIFY(!qet_update::install(plan(QStringLiteral("msi"), tmp.filePath(QStringLiteral("b.zip")), app), &error));
			// a name leaving the folder (QetZip refuses to write one,
			// so the archive is made with miniz)
		mz_zip_archive w{};
		QVERIFY(mz_zip_writer_init_heap(&w, 0, 0));
		QVERIFY(mz_zip_writer_add_mem(&w, "qelectrotech.exe", "new", 3, MZ_DEFAULT_COMPRESSION));
		QVERIFY(mz_zip_writer_add_mem(&w, "../evil.txt", "x", 1, MZ_DEFAULT_COMPRESSION));
		void *buf = nullptr;
		size_t size = 0;
		QVERIFY(mz_zip_writer_finalize_heap_archive(&w, &buf, &size));
		write(tmp.filePath(QStringLiteral("c.zip")), QByteArray(static_cast<const char *>(buf), int(size)));
		mz_zip_writer_end(&w);
		QVERIFY(!qet_update::install(plan(QStringLiteral("zip"), tmp.filePath(QStringLiteral("c.zip")), app,
						  QStringLiteral("qelectrotech.exe")), &error));
		QVERIFY(QString::fromStdString(error).contains(QStringLiteral("outside")));
		QVERIFY(!QFile::exists(tmp.filePath(QStringLiteral("evil.txt"))));
		QCOMPARE(read(app + QStringLiteral("/qelectrotech.exe")), QByteArray("old"));
		QVERIFY(!QFile::exists(app + QStringLiteral(".new")));
		QVERIFY(!QFile::exists(app + QStringLiteral(".old")));
	}
};

QTEST_GUILESS_MAIN(TestUpdater)
#include "tst_updater.moc"
