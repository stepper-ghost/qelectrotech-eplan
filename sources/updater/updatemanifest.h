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
#ifndef UPDATEMANIFEST_H
#define UPDATEMANIFEST_H

#include <QHash>
#include <QJsonObject>
#include <QMetaType>
#include <QString>
#include <QUrl>

/**
	@brief One build on the update source: a GitHub release of the
	repository QElectroTech was built for (dev_doc/updater.md).

	The release carries the packages and "qet-update.json":
	@code
	{"format": 1, "repository": "owner/repo", "build": 42,
	 "commit": "<sha>", "version": "0.100.0", "date": "…", "notes": "…",
	 "packages": {"windows-x86_64": {"file": "….zip", "kind": "zip",
	                "executable": "qelectrotech.exe", "sha256": "…", "size": 1},
	              "linux-x86_64": {"file": "….AppImage", "kind": "file",
	                "sha256": "…", "size": 1}}}
	@endcode
*/
struct UpdateRelease
{
	struct Package
	{
		QString file;		///< the asset's name in the release
		QString kind;		///< "zip" (program folder) or "file" (AppImage)
		QString executable;	///< the program in the folder (zip)
		QString sha256;		///< lower case hex
		qint64 size = 0;
		QUrl url;		///< where the asset is downloaded from
	};

	bool valid = false;
	QString repository, commit, version, date, notes, tag;
	int build = 0;
	QUrl page;			///< the release on GitHub
	QHash<QString, Package> packages;

		/**
			@brief Read a release.
			@param release GitHub's answer for the release
			(…/releases/latest): tag_name, html_url, body, assets
			@param manifest the contents of its qet-update.json
			@param repository the repository this build updates from:
			a manifest naming another one is refused
		*/
	static UpdateRelease parse(const QJsonObject &release, const QJsonObject &manifest,
				   const QString &repository, QString *error);

		/**
			@brief The release of the newest build in GitHub's list of
			releases: tag "build-<N>" with the highest N, published
			(no draft, no pre-release), with a qet-update.json. Empty
			when there is none.
		*/
	static QJsonObject newestBuild(const QJsonArray &releases);
		/// the build number of tag "build-<N>", or 0
	static int tagBuild(const QString &tag);

		/// the download address of asset @p name of @p release, or empty
	static QUrl assetUrl(const QJsonObject &release, const QString &name);

		/// "windows-x86_64", "linux-x86_64", "macos-arm64" …
	static QString platformKey();

		/// whether this release is newer than build @p current
	bool isNewerThan(int current) const { return valid && build > current; }

		/// the package for this computer, or nullptr
	const Package *package() const;
};

Q_DECLARE_METATYPE(UpdateRelease)

#endif // UPDATEMANIFEST_H
