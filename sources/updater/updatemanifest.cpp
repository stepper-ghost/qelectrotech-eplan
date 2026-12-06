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
#include "updatemanifest.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QSysInfo>

UpdateRelease UpdateRelease::parse(const QJsonObject &release, const QJsonObject &manifest,
				   const QString &repository, QString *error)
{
	UpdateRelease r;
	auto fail = [&](const QString &why) {
		if (error) *error = why;
		return UpdateRelease();
	};
	if (manifest.value(QStringLiteral("format")).toInt() != 1)
		return fail(QStringLiteral("qet-update.json: unknown format"));
	r.repository = manifest.value(QStringLiteral("repository")).toString();
	if (repository.isEmpty() || r.repository.compare(repository, Qt::CaseInsensitive) != 0)
		return fail(QStringLiteral("qet-update.json is for %1, this build updates from %2")
			    .arg(r.repository, repository));
	r.build = manifest.value(QStringLiteral("build")).toInt();
	if (r.build <= 0) return fail(QStringLiteral("qet-update.json: no build number"));
	r.commit = manifest.value(QStringLiteral("commit")).toString();
	r.version = manifest.value(QStringLiteral("version")).toString();
	r.date = manifest.value(QStringLiteral("date")).toString();
	r.tag = release.value(QStringLiteral("tag_name")).toString();
	if (tagBuild(r.tag) > 0 && tagBuild(r.tag) != r.build)
		return fail(QStringLiteral("release %1 holds the manifest of build %2").arg(r.tag).arg(r.build));
	r.page = QUrl(release.value(QStringLiteral("html_url")).toString());
		// the release text on GitHub, else the manifest's
	r.notes = release.value(QStringLiteral("body")).toString();
	if (r.notes.trimmed().isEmpty()) r.notes = manifest.value(QStringLiteral("notes")).toString();

	static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
	const QJsonObject packages = manifest.value(QStringLiteral("packages")).toObject();
	for (auto it = packages.begin(); it != packages.end(); ++it) {
		const QJsonObject o = it.value().toObject();
		Package p;
		p.file = o.value(QStringLiteral("file")).toString();
		p.kind = o.value(QStringLiteral("kind")).toString();
		p.executable = o.value(QStringLiteral("executable")).toString();
		p.sha256 = o.value(QStringLiteral("sha256")).toString().toLower();
		p.size = qint64(o.value(QStringLiteral("size")).toDouble());
		p.url = assetUrl(release, p.file);
		if (p.file.isEmpty() || !hex.match(p.sha256).hasMatch() || p.size <= 0
		    || (p.kind != QLatin1String("zip") && p.kind != QLatin1String("file"))
		    || (p.kind == QLatin1String("zip") && p.executable.isEmpty())
		    || p.executable.contains(QLatin1String(".."))
		    || !p.url.isValid() || p.url.scheme() != QLatin1String("https"))
			return fail(QStringLiteral("qet-update.json: package %1 is incomplete or not in the release").arg(it.key()));
		r.packages.insert(it.key(), p);
	}
	r.valid = true;
	return r;
}

int UpdateRelease::tagBuild(const QString &tag)
{
	static const QRegularExpression build_tag(QStringLiteral("^build-([0-9]+)$"));
	const QRegularExpressionMatch m = build_tag.match(tag);
	return m.hasMatch() ? m.captured(1).toInt() : 0;
}

QJsonObject UpdateRelease::newestBuild(const QJsonArray &releases)
{
	QJsonObject best;
	int best_build = 0;
	for (const QJsonValue &v : releases) {
		const QJsonObject r = v.toObject();
		if (r.value(QStringLiteral("draft")).toBool() || r.value(QStringLiteral("prerelease")).toBool())
			continue;
		const int build = tagBuild(r.value(QStringLiteral("tag_name")).toString());
		if (build <= best_build || assetUrl(r, QStringLiteral("qet-update.json")).isEmpty())
			continue;
		best = r;
		best_build = build;
	}
	return best;
}

QUrl UpdateRelease::assetUrl(const QJsonObject &release, const QString &name)
{
	for (const QJsonValue &v : release.value(QStringLiteral("assets")).toArray()) {
		const QJsonObject a = v.toObject();
		if (a.value(QStringLiteral("name")).toString() == name)
			return QUrl(a.value(QStringLiteral("browser_download_url")).toString());
	}
	return QUrl();
}

QString UpdateRelease::platformKey()
{
	QString arch = QSysInfo::currentCpuArchitecture();
	if (arch == QLatin1String("x86_64") || arch == QLatin1String("amd64")) arch = QStringLiteral("x86_64");
#if defined(Q_OS_WIN)
	return QStringLiteral("windows-") + arch;
#elif defined(Q_OS_MACOS)
	return QStringLiteral("macos-") + arch;
#else
	return QStringLiteral("linux-") + arch;
#endif
}

const UpdateRelease::Package *UpdateRelease::package() const
{
	const auto it = packages.constFind(platformKey());
	return it == packages.constEnd() ? nullptr : &it.value();
}
