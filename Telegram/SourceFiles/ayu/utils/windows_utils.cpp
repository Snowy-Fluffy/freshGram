// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#ifdef Q_OS_WIN

#include "ayu/utils/windows_utils.h"

#include "ayu/ui/ayu_logo.h"
#include "base/platform/win/base_windows_winrt.h"
#include "platform/win/windows_app_user_model_id.h"

#include <propvarutil.h>
#include <ShlObj_core.h>

bool hasIcon(IShellLink *link, const QString &iconPath) {
	WCHAR stored[MAX_PATH] = { 0 };
	auto index = 0;
	if (!SUCCEEDED(link->GetIconLocation(stored, MAX_PATH, &index)) || index) {
		return false;
	}
	// WHY: the shell may keep the path with variables like %APPDATA%.
	WCHAR expanded[MAX_PATH] = { 0 };
	const auto length = ExpandEnvironmentStrings(stored, expanded, MAX_PATH);
	if (!length || length > MAX_PATH) {
		return false;
	}
	const auto current = QDir::fromNativeSeparators(
		QString::fromWCharArray(expanded));
	return !current.compare(
		QDir::fromNativeSeparators(iconPath),
		Qt::CaseInsensitive);
}

void processIcon(QString shortcut, QString iconPath) {
	if (!QFile::exists(shortcut)) {
		return;
	}

	IShellLink *pShellLink = NULL;
	IPersistFile *pPersistFile = NULL;

	HRESULT hr = CoCreateInstance(CLSID_ShellLink,
								  NULL,
								  CLSCTX_INPROC_SERVER,
								  IID_IShellLink,
								  (void**) &pShellLink);
	if (SUCCEEDED(hr)) {
		hr = pShellLink->QueryInterface(IID_IPersistFile, (void**) &pPersistFile);
		if (SUCCEEDED(hr)) {
			const auto shortcutPath = shortcut.toStdWString();

			if (SUCCEEDED(pPersistFile->Load(shortcutPath.c_str(), STGM_READWRITE))
				&& !hasIcon(pShellLink, iconPath)) {
				pShellLink->SetIconLocation(iconPath.toStdWString().c_str(), 0);
				if (SUCCEEDED(pPersistFile->Save(shortcutPath.c_str(), TRUE))) {
					SHChangeNotify(
						SHCNE_UPDATEITEM,
						SHCNF_PATHW,
						shortcutPath.c_str(),
						nullptr);
				}
			}

			pPersistFile->Release();
		}

		pShellLink->Release();
	}
}

void processLegacy(const QString &iconPath) {
	const auto appdata = QDir::fromNativeSeparators(qgetenv("APPDATA"));
	const auto folder = appdata + "/Microsoft/Internet Explorer/Quick Launch/User Pinned/TaskBar/";
	for (const auto &name : { "freshGram.lnk", "AyuGram Desktop.lnk", "AyuGram.lnk" }) {
		const auto shortcut = folder + name;
		if (QFile::exists(shortcut)) {
			processIcon(shortcut, iconPath);
			return;
		}
	}
}

void processNewPinned(const QString &iconPath) {
	if (!SUCCEEDED(CoInitialize(0))) {
		return;
	}
	const auto coGuard = gsl::finally([]
	{
		CoUninitialize();
	});

	const auto path = Platform::AppUserModelId::PinnedIconsPath();
	const auto native = QDir::toNativeSeparators(path).toStdWString();

	const auto srcid = Platform::AppUserModelId::MyExecutablePathId();
	if (!srcid) {
		return;
	}

	WIN32_FIND_DATA findData;
	HANDLE findHandle = FindFirstFileEx(
		(native + L"*").c_str(),
		FindExInfoStandard,
		&findData,
		FindExSearchNameMatch,
		0,
		0);
	if (findHandle == INVALID_HANDLE_VALUE) {
		return;
	}

	do {
		std::wstring fname = native + findData.cFileName;
		const auto filePath = QString::fromStdWString(fname);
		if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
			continue;
		}

		DWORD attributes = GetFileAttributes(fname.c_str());
		if (attributes >= 0xFFFFFFF) {
			continue; // file does not exist
		}

		auto shellLink = base::WinRT::TryCreateInstance<IShellLink>(
			CLSID_ShellLink);
		if (!shellLink) {
			continue;
		}

		auto persistFile = shellLink.try_as<IPersistFile>();
		if (!persistFile) {
			continue;
		}

		auto hr = persistFile->Load(fname.c_str(), STGM_READWRITE);
		if (!SUCCEEDED(hr)) continue;

		WCHAR dst[MAX_PATH] = {0};
		hr = shellLink->GetPath(dst, MAX_PATH, nullptr, 0);
		if (!SUCCEEDED(hr)) continue;

		if (Platform::AppUserModelId::GetUniqueFileId(dst) == srcid) {
			auto propertyStore = shellLink.try_as<IPropertyStore>();
			if (!propertyStore) {
				continue;
			}

			processIcon(filePath, iconPath);
		}
	} while (FindNextFile(findHandle, &findData));
	DWORD errorCode = GetLastError();
	if (errorCode && errorCode != ERROR_NO_MORE_FILES) {
		return;
	}
	FindClose(findHandle);
}

void processNewShortcuts(const QString &iconPath) {
	const auto path = Platform::AppUserModelId::systemShortcutPath();
	if (path.isEmpty()) {
		return;
	}

	const auto shortcuts = {
		path + u"freshGram/freshGram.lnk"_q,
		path + u"freshGram.lnk"_q,
		path + u"AyuGram Desktop/AyuGram.lnk"_q,
		path + u"AyuGram/AyuGram.lnk"_q,
		path + u"AyuGram.lnk"_q,
	};
	for (const auto &shortcut : shortcuts) {
		const auto native = QDir::toNativeSeparators(shortcut).toStdWString();

		DWORD attributes = GetFileAttributes(native.c_str());
		if (attributes >= 0xFFFFFFF) {
			continue;
		}

		processIcon(QString::fromStdWString(native), iconPath);
	}
}

void reloadAppIconFromTaskBar(bool resetIconCache) {
	const auto iconPath = AyuAssets::appIcoPath();

	processNewPinned(iconPath);
	processNewShortcuts(iconPath);
	processLegacy(iconPath);

	if (resetIconCache) { // it makes the whole desktop blink
		SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
	}
}

#endif
