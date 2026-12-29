// This is the source code of freshGram.
#include "ayu/ui/settings/settings_profiles.h"

#include "lang_auto.h"
#include "ayu/ayu_settings.h"
#include "ayu/features/passcode_guard/passcode_guard.h"
#include "ayu/ui/settings/settings_main.h"
#include "ayu/utils/fresh_profiles.h"
#include "ayu/utils/fresh_tdata_export.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_user.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "mainwindow.h"
#include "settings/cloud_password/settings_cloud_password_common.h"
#include "settings/settings_builder.h"
#include "storage/localstorage.h"
#include "storage/storage_domain.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "ui/toast/toast.h"
#include "ui/ui_utility.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "wallet/wallet_session.h"
#include "window/window_session_controller.h"

namespace Settings {

using namespace Builder;

namespace {

using FreshProfiles::Profile;

constexpr auto kMaxNameLength = 64;

[[nodiscard]] QString ProfileName(const Profile &profile) {
	return profile.main ? tr::fresh_ProfileMain(tr::now) : profile.name;
}

void ProfileNameBox(
		not_null<Ui::GenericBox*> box,
		tr::phrase<> title,
		const QString &current,
		Fn<bool(QString)> save) {
	box->setTitle(title());
	const auto field = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		Ui::InputField::Mode::SingleLine,
		tr::fresh_ProfileName(),
		current));
	field->setMaxLength(kMaxNameLength);
	box->setFocusCallback([=] { field->setFocusFast(); });
	const auto submit = [=] {
		const auto name = field->getLastText().trimmed();
		if (name.isEmpty()) {
			field->showError();
		} else if (save(name)) {
			box->closeBox();
		} else {
			box->showToast(tr::fresh_ProfileFailed(tr::now));
		}
	};
	field->submits() | rpl::on_next(submit, field->lifetime());
	box->addButton(tr::lng_settings_save(), submit);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void StartCopy(
		not_null<Window::SessionController*> controller,
		const Profile &source,
		Fn<void()> changed) {
	const auto path = FreshProfiles::MakeFolder();
	if (path.isEmpty()) {
		controller->showToast(tr::fresh_ProfileCopyFailed(tr::now));
		return;
	}
	controller->showToast(tr::fresh_ProfileCopying(tr::now));
	const auto weak = base::make_weak(controller);
	crl::async([=, from = source.path, name = source.name] {
		const auto copied = FreshProfiles::Copy(from, path);
		crl::on_main([=] {
			const auto added = copied && FreshProfiles::Add(name, path);
			changed();
			if (const auto strong = weak.get()) {
				strong->showToast(added
					? tr::fresh_ProfileCopied(
						tr::now,
						lt_path,
						QDir::toNativeSeparators(path))
					: copied
					? tr::fresh_ProfileFailed(tr::now)
					: tr::fresh_ProfileCopyFailed(tr::now));
			}
		});
	});
}

void AddExistingProfile(
		not_null<Window::SessionController*> controller,
		Fn<void()> changed) {
	const auto weak = base::make_weak(controller);
	const auto chosen = [=](const QString &folder) {
		using Status = FreshProfiles::FindStatus;
		const auto found = FreshProfiles::Find(folder);
		switch (found.status) {
		case Status::NotFound:
			controller->showToast(tr::fresh_ProfileNotFound(tr::now));
			return;
		case Status::Duplicate:
			controller->showToast(tr::fresh_ProfileDuplicate(tr::now));
			return;
		case Status::Running:
			controller->showToast(tr::fresh_TdataMoveRunning(tr::now));
			return;
		case Status::Success:
			break;
		}
		StartCopy(controller, found.profile, changed);
	};
	const auto choose = [=] {
		FileDialog::GetFolder(
			controller->widget().get(),
			tr::fresh_ProfileAdd(tr::now),
			QString(),
			crl::guard(controller, [=](QString &&folder) {
				if (!folder.isEmpty()) {
					chosen(folder);
				}
			}));
	};
	controller->show(Ui::MakeConfirmBox({
		.text = tr::fresh_ProfileAddAbout(),
		.confirmed = [=](Fn<void()> close) {
			close();
			if (weak) {
				choose();
			}
		},
		.confirmText = tr::fresh_PluginFolderChoose(),
		.title = tr::fresh_ProfileAdd(),
	}));
}

void OpenProfile(
		not_null<Window::SessionController*> controller,
		const Profile &profile) {
	if (!FreshProfiles::Open(profile)) {
		controller->showToast(tr::fresh_ProfileOpenFailed(tr::now));
	}
}

void DeleteProfile(
		not_null<Window::SessionController*> controller,
		const Profile &profile,
		Fn<void()> changed) {
	const auto weak = base::make_weak(controller);
	const auto path = QDir::toNativeSeparators(
		FreshProfiles::RemovalPath(profile));
	const auto remove = [=] {
		if (FreshProfiles::Running(profile)) {
			controller->showToast(tr::fresh_TdataMoveRunning(tr::now));
			return;
		}
		const auto failed = tr::fresh_ProfileRemoveFailed(
			tr::now,
			lt_path,
			path);
		const auto left = FreshProfiles::Remove(profile);
		if (!left) {
			controller->showToast(failed);
			return;
		}
		changed();
		if (left->isEmpty()) {
			return;
		}
		crl::async([=, path = *left] {
			if (FreshProfiles::Erase(path)) {
				return;
			}
			crl::on_main([=] {
				if (const auto strong = weak.get()) {
					strong->showToast(tr::fresh_ProfileRemoveFailed(
						tr::now,
						lt_path,
						QDir::toNativeSeparators(path)));
				}
			});
		});
	};
	controller->show(Ui::MakeConfirmBox({
		.text = tr::fresh_ProfileRemoveAbout(
			tr::now,
			lt_name,
			profile.name,
			lt_path,
			path),
		.confirmed = [=](Fn<void()> close) {
			close();
			if (weak) {
				remove();
			}
		},
		.confirmText = tr::lng_box_delete(),
		.confirmStyle = &st::attentionBoxButton,
	}));
}

void CopySettings(
		not_null<Window::SessionController*> controller,
		const Profile &profile) {
	const auto weak = base::make_weak(controller);
	const auto name = ProfileName(profile);
	const auto from = QDir::cleanPath(cWorkingDir() + u"tdata"_q);
	const auto to = FreshTdataExport::TargetPath(profile.path);
	const auto finish = [=](bool copied) {
		const auto success = copied
			&& !FreshProfiles::Running(profile)
			&& AyuSettings::copyTo(to)
			&& Local::copySettingsTo(to);
		if (const auto strong = weak.get()) {
			strong->showToast(success
				? tr::fresh_ProfileCopySettingsDone(tr::now, lt_name, name)
				: tr::fresh_ProfileCopySettingsFailed(tr::now));
		}
	};
	const auto start = [=] {
		if (!QFileInfo(to).isDir()) {
			controller->showToast(tr::fresh_ProfileOpenFailed(tr::now));
			return;
		} else if (FreshProfiles::Running(profile)) {
			controller->showToast(tr::fresh_TdataMoveRunning(tr::now));
			return;
		}
		crl::async([=] {
			const auto copied = FreshProfiles::CopyAppearanceFiles(from, to);
			crl::on_main(&Core::App(), [=] { finish(copied); });
		});
	};
	controller->show(Ui::MakeConfirmBox({
		.text = tr::fresh_ProfileCopySettingsAbout(tr::now, lt_name, name),
		.confirmed = [=](Fn<void()> close) {
			close();
			if (weak) {
				start();
			}
		},
		.confirmText = tr::fresh_ProfileCopySettingsButton(),
		.title = tr::fresh_ProfileCopySettings(),
	}));
}

void FillProfileMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		const Profile &profile,
		Fn<void()> changed) {
	if (!profile.current) {
		menu->addAction(tr::lng_open_link(tr::now), [=] {
			OpenProfile(controller, profile);
		}, &st::menuIconNewWindow);
	}
	menu->addAction(tr::lng_context_show_in_folder(tr::now), [=] {
		File::ShowInFolder(profile.path + u"tdata"_q);
	}, &st::menuIconShowInFolder);
	if (!profile.byDefault) {
		menu->addAction(tr::fresh_ProfileMakeDefault(tr::now), [=] {
			if (FreshProfiles::SetDefault(profile)) {
				changed();
			} else {
				controller->showToast(tr::fresh_ProfileFailed(tr::now));
			}
		}, &st::menuIconFave);
	}
	if (!profile.current) {
		menu->addAction(tr::fresh_ProfileCopySettings(tr::now), [=] {
			CopySettings(controller, profile);
		}, &st::menuIconPalette);
	}
	if (profile.main) {
		return;
	}
	menu->addAction(tr::lng_settings_rename_device(tr::now), [=] {
		controller->show(Box(
			ProfileNameBox,
			tr::lng_settings_rename_device,
			profile.name,
			[=](QString name) {
				if (!FreshProfiles::Rename(profile.path, name)) {
					return false;
				}
				changed();
				return true;
			}));
	}, &st::menuIconEdit);
	if (profile.current) {
		return;
	}
	menu->addAction(tr::fresh_ProfileRemove(tr::now), [=] {
		DeleteProfile(controller, profile, changed);
	}, &st::menuIconDelete);
}

[[nodiscard]] rpl::producer<QString> AccountsText(const Profile &profile) {
	const auto text = [](int count) {
		return tr::fresh_ProfileAccounts(tr::now, lt_count, count);
	};
	if (profile.current) {
		return rpl::single(rpl::empty) | rpl::then(
			Core::App().domain().accountsChanges()
		) | rpl::map([=] {
			return text(Core::App().domain().accountsAuthedCount());
		});
	}
	return [=](auto consumer) {
		auto lifetime = rpl::lifetime();
		const auto guard = lifetime.make_state<base::has_weak_ptr>();
		const auto tdata = FreshTdataExport::TargetPath(profile.path);
		consumer.put_next(QString());
		auto done = crl::guard(guard, [=](
				FreshTdataExport::AccountsCount result) {
			using Status = Storage::KeyFileStatus;
			switch (result.status) {
			case Status::Opened:
			case Status::Absent:
				consumer.put_next(text(result.count));
				return;
			case Status::PasscodeNeeded:
			case Status::WrongPasscode:
				consumer.put_next(tr::fresh_ProfileLocked(tr::now));
				return;
			case Status::Unreadable:
				return;
			}
		});
		crl::async([=, done = std::move(done)]() mutable {
			const auto result = FreshTdataExport::CountAccounts(tdata);
			crl::on_main([=, done = std::move(done)]() mutable {
				done(result);
			});
		});
		return lifetime;
	};
}

[[nodiscard]] rpl::producer<QString> ProfileLabel(const Profile &profile) {
	return AccountsText(profile) | rpl::map([=](const QString &accounts) {
		auto parts = QStringList();
		if (profile.current) {
			parts.push_back(tr::fresh_ProfileCurrent(tr::now));
		}
		if (!accounts.isEmpty()) {
			parts.push_back(accounts);
		}
		return parts.join(u", "_q);
	});
}

void SetupProfiles(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller) {
	struct State {
		base::unique_qptr<Ui::PopupMenu> menu;
		Fn<void()> rebuild;
	};
	const auto list = container->add(
		object_ptr<Ui::VerticalLayout>(container));
	const auto state = list->lifetime().make_state<State>();
	const auto changed = crl::guard(list, [=] {
		Ui::PostponeCall(list, [=] { state->rebuild(); });
	});
	state->rebuild = [=] {
		state->menu = nullptr;
		list->clear();
		for (const auto &profile : FreshProfiles::List()) {
			const auto button = AddButtonWithLabel(
				list,
				rpl::single(profile.byDefault
					? tr::fresh_ProfileDefault(
						tr::now,
						lt_name,
						ProfileName(profile))
					: ProfileName(profile)),
				ProfileLabel(profile),
				st::settingsButton,
				{ profile.byDefault
					? &st::menuIconFave
					: &st::menuIconProfile });
			button->addClickHandler([=] {
				state->menu = base::make_unique_q<Ui::PopupMenu>(
					button,
					st::popupMenuWithIcons);
				FillProfileMenu(
					state->menu.get(),
					controller,
					profile,
					changed);
				state->menu->popup(QCursor::pos());
			});
		}
		list->resizeToWidth(container->width());
	};
	state->rebuild();

	AddButtonWithIcon(
		container,
		tr::fresh_ProfileCreate(),
		st::settingsButtonActive,
		{ &st::menuIconAdd }
	)->addClickHandler([=] {
		controller->show(Box(
			ProfileNameBox,
			tr::fresh_ProfileCreate,
			QString(),
			[=](QString name) {
				if (!FreshProfiles::Create(name)) {
					return false;
				}
				changed();
				return true;
			}));
	});
	AddButtonWithIcon(
		container,
		tr::fresh_ProfileAdd(),
		st::settingsButtonActive,
		{ &st::menuIconAddToFolder }
	)->addClickHandler([=] {
		AddExistingProfile(controller, changed);
	});
}

[[nodiscard]] QString AccountLabel(not_null<Main::Session*> session) {
	const auto user = session->user();
	const auto username = user->username();
	return user->name() + u" ("_q + (username.isEmpty()
		? Ui::FormatPhone(user->phone())
		: ('@' + username)) + ')';
}

using WeakSession = base::weak_ptr<Main::Session>;

[[nodiscard]] std::vector<WeakSession> CollectSessions() {
	auto result = std::vector<WeakSession>();
	for (const auto &account : Core::App().domain().orderedAccounts()) {
		if (const auto session = account->maybeSession()) {
			result.push_back(base::make_weak(session));
		}
	}
	return result;
}

struct PasswordError {
	not_null<Ui::FlatLabel*> label;

	void show(
			not_null<Ui::PasswordInput*> field,
			const QString &text) const {
		label->setText(text);
		label->show();
		field->selectAll();
		field->setFocus();
		field->showError();
	}
	void hideOnChange(not_null<Ui::PasswordInput*> field) const {
		QObject::connect(field, &Ui::MaskedInputField::changed, [=, *this] {
			label->hide();
		});
	}
};

[[nodiscard]] Ui::PasswordInput *AddCurrentPasscode(
		not_null<Ui::VerticalLayout*> content) {
	return Core::App().domain().local().hasPasscode()
		? CloudPassword::AddPasswordField(
			content,
			tr::lng_passcode_enter_old(),
			QString()).get()
		: nullptr;
}

void CheckCurrentPasscode(
		not_null<Ui::GenericBox*> box,
		Ui::PasswordInput *current,
		PasswordError error,
		not_null<bool*> busy,
		Fn<void()> done) {
	if (!current) {
		done();
		return;
	} else if (current->text().isEmpty()) {
		current->setFocus();
		current->showError();
		return;
	} else if (!passcodeCanTry()) {
		error.show(current, tr::lng_flood_error(tr::now));
		return;
	}
	*busy = true;
	Storage::DeriveOnWorker(
		Core::App().domain().local().prepareOpen(current->text().toUtf8()),
		crl::guard(box, [=](Storage::PasscodeDerivation &&derived) {
			*busy = false;
			const auto &local = Core::App().domain().local();
			switch (local.checkPasscodeResult(std::move(derived))) {
			case Storage::PasscodeCheck::Failed:
				error.show(current, tr::fresh_PasscodeKeyUnavailable(tr::now));
				return;
			case Storage::PasscodeCheck::Wrong:
				cSetPasscodeBadTries(cPasscodeBadTries() + 1);
				cSetPasscodeLastTry(crl::now());
				error.show(current, tr::lng_passcode_wrong(tr::now));
				return;
			case Storage::PasscodeCheck::Correct:
				break;
			}
			FreshPasscodeGuard::RegisterSuccess();
			done();
		}));
}

void ExportToFolder(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		std::vector<WeakSession> selected,
		const QByteArray &passcode) {
	FileDialog::GetFolder(
		box.get(),
		tr::fresh_TdataExport(tr::now),
		QString(),
		crl::guard(box, [=](QString &&folder) {
			if (folder.isEmpty()) {
				return;
			}
			auto sessions = std::vector<not_null<Main::Session*>>();
			for (const auto &weak : selected) {
				const auto session = weak.get();
				if (!session) {
					box->showToast(tr::fresh_TdataExportFailed(tr::now));
					return;
				}
				sessions.push_back(session);
			}
			using Result = FreshTdataExport::Result;
			switch (FreshTdataExport::Export(sessions, folder, passcode)) {
			case Result::AlreadyExists:
				box->showToast(tr::fresh_TdataExportExists(tr::now));
				return;
			case Result::Failed:
				box->showToast(tr::fresh_TdataExportFailed(tr::now));
				return;
			case Result::Success:
				break;
			}
			const auto path = FreshTdataExport::TargetPath(folder);
			controller->show(Ui::MakeConfirmBox({
				.text = tr::fresh_TdataExportDone(
					tr::now,
					lt_path,
					QDir::toNativeSeparators(path)),
				.confirmed = [=](Fn<void()> close) {
					File::ShowInFolder(path);
					close();
				},
				.confirmText = tr::lng_context_show_in_folder(),
				.cancelText = tr::lng_close(),
			}));
			box->closeBox();
		}));
}

void ExportBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	struct Entry {
		WeakSession session;
		not_null<Ui::Checkbox*> checkbox;
	};
	box->setTitle(tr::fresh_TdataExport());
	const auto content = box->verticalLayout();

	const auto entries = box->lifetime().make_state<std::vector<Entry>>();
	const auto selected = [=] {
		auto result = std::vector<WeakSession>();
		for (const auto &entry : *entries) {
			if (entry.checkbox->checked()) {
				result.push_back(entry.session);
			}
		}
		return result;
	};
	for (const auto &weak : CollectSessions()) {
		const auto checkbox = content->add(
			object_ptr<Ui::Checkbox>(
				content,
				AccountLabel(weak.get()),
				(weak.get() == &controller->session()),
				st::defaultBoxCheckbox),
			st::boxRowPadding + style::margins(0, 0, 0, st::boxOptionListSkip));
		entries->push_back({ weak, checkbox });
		checkbox->checkedChanges(
		) | rpl::on_next([=](bool checked) {
			if (checked && selected().size() > FreshTdataExport::kMaxAccounts) {
				checkbox->setChecked(false);
				box->showToast(tr::fresh_TdataExportLimit(
					tr::now,
					lt_limit,
					QString::number(FreshTdataExport::kMaxAccounts)));
			}
		}, checkbox->lifetime());
	}
	Ui::AddSkip(content);
	Ui::AddDividerText(content, tr::fresh_TdataExportWarning());
	Ui::AddSkip(content);

	const auto current = AddCurrentPasscode(content);
	const auto created = CloudPassword::AddPasswordField(
		content,
		tr::fresh_TdataExportPasscode(),
		QString());
	const auto repeated = CloudPassword::AddPasswordField(
		content,
		tr::lng_passcode_confirm_new(),
		QString());
	const auto error = PasswordError{
		CloudPassword::AddError(content, created),
	};
	error.hideOnChange(repeated);
	if (current) {
		error.hideOnChange(current);
	}

	const auto busy = box->lifetime().make_state<bool>(false);
	const auto submit = [=] {
		if (*busy) {
			return;
		}
		auto sessions = selected();
		if (sessions.empty()) {
			box->showToast(tr::fresh_TdataExportChoose(tr::now));
			return;
		}
		const auto passcode = created->text();
		if (passcode != repeated->text()) {
			error.show(repeated, tr::lng_passcode_differ(tr::now));
			return;
		}
		CheckCurrentPasscode(box, current, error, busy, [=] {
			ExportToFolder(box, controller, sessions, passcode.toUtf8());
		});
	};
	box->setFocusCallback([=] {
		(current ? current : created.get())->setFocusFast();
	});
	box->addButton(tr::fresh_PluginFolderChoose(), submit);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void FinishMove(not_null<Main::Session*> session, const Profile &profile) {
	const auto text = tr::fresh_TdataMoveDone(
		tr::now,
		lt_name,
		AccountLabel(session),
		lt_profile,
		ProfileName(profile));
	const auto account = base::make_weak(&session->account());
	crl::on_main(&Core::App(), [=] {
		if (const auto strong = account.get()) {
			strong->forcedLogOut();
		}
		Ui::show(Ui::MakeConfirmBox({
			.text = text,
			.confirmed = [=](Fn<void()> close) {
				if (!FreshProfiles::Open(profile)) {
					Ui::Toast::Show(tr::fresh_ProfileOpenFailed(tr::now));
				}
				close();
			},
			.confirmText = tr::lng_open_link(),
			.cancelText = tr::lng_close(),
		}));
	});
}

void MoveBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		std::vector<Profile> targets) {
	box->setTitle(tr::fresh_TdataMove());
	const auto content = box->verticalLayout();
	const auto margins = st::boxRowPadding
		+ style::margins(0, 0, 0, st::boxOptionListSkip);

	const auto sessions = CollectSessions();
	const auto active = ranges::find(
		sessions,
		&controller->session(),
		&WeakSession::get);
	const auto account = std::make_shared<Ui::RadiobuttonGroup>(
		(active != end(sessions)) ? int(active - begin(sessions)) : 0);
	for (auto i = 0; i != int(sessions.size()); ++i) {
		content->add(
			object_ptr<Ui::Radiobutton>(
				content,
				account,
				i,
				AccountLabel(sessions[i].get()),
				st::defaultBoxCheckbox),
			margins);
	}
	Ui::AddSubsectionTitle(content, tr::fresh_TdataMoveTo());
	const auto target = std::make_shared<Ui::RadiobuttonGroup>(0);
	for (auto i = 0; i != int(targets.size()); ++i) {
		content->add(
			object_ptr<Ui::Radiobutton>(
				content,
				target,
				i,
				ProfileName(targets[i]),
				st::defaultBoxCheckbox),
			margins);
	}
	Ui::AddSkip(content);
	Ui::AddDividerText(content, tr::fresh_TdataMoveWarning());
	Ui::AddSkip(content);

	const auto current = AddCurrentPasscode(content);
	const auto wrap = content->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			content,
			object_ptr<Ui::VerticalLayout>(content)));
	const auto theirs = CloudPassword::AddPasswordField(
		wrap->entity(),
		tr::fresh_TdataMovePasscode(),
		QString());
	wrap->hide(anim::type::instant);
	const auto error = PasswordError{
		CloudPassword::AddError(content, theirs),
	};
	if (current) {
		error.hideOnChange(current);
	}
	target->setChangedCallback([=](int) {
		theirs->clear();
		wrap->hide(anim::type::normal);
	});

	const auto busy = box->lifetime().make_state<bool>(false);
	const auto write = [=](
			WeakSession weak,
			const Profile &profile,
			Storage::KeyFileAccess access) {
		using Status = Storage::KeyFileStatus;
		switch (access.status) {
		case Status::PasscodeNeeded:
			wrap->show(anim::type::normal);
			theirs->setFocus();
			return;
		case Status::WrongPasscode:
			wrap->show(anim::type::normal);
			error.show(theirs, tr::lng_passcode_wrong(tr::now));
			return;
		case Status::Unreadable:
			box->showToast(tr::fresh_TdataMoveFailed(tr::now));
			return;
		case Status::Absent:
		case Status::Opened:
			break;
		}
		const auto session = weak.get();
		if (!session || session->account().loggingOut()) {
			box->showToast(tr::fresh_TdataMoveFailed(tr::now));
			return;
		} else if (FreshProfiles::Running(profile)) {
			box->showToast(tr::fresh_TdataMoveRunning(tr::now));
			return;
		}
		using Result = FreshTdataExport::AddResult;
		switch (FreshTdataExport::AddAccount(
			session,
			FreshTdataExport::TargetPath(profile.path),
			access.localKey)) {
		case Result::Duplicate:
			box->showToast(tr::fresh_TdataMoveDuplicate(tr::now));
			return;
		case Result::Full:
			box->showToast(tr::fresh_TdataMoveFull(tr::now));
			return;
		case Result::Failed:
			box->showToast(tr::fresh_TdataMoveFailed(tr::now));
			return;
		case Result::Success:
			break;
		}
		FinishMove(session, profile);
		box->closeBox();
	};
	const auto start = [=](WeakSession weak, const Profile &profile) {
		*busy = true;
		const auto tdata = FreshTdataExport::TargetPath(profile.path);
		const auto passcode = theirs->text().toUtf8();
		auto done = crl::guard(box, [=](Storage::KeyFileAccess access) {
			*busy = false;
			write(weak, profile, std::move(access));
		});
		crl::async([=, done = std::move(done)]() mutable {
			auto access = Storage::OpenKeyFile(tdata, passcode);
			crl::on_main([
				done = std::move(done),
				access = std::move(access)
			]() mutable {
				done(std::move(access));
			});
		});
	};
	const auto submit = [=] {
		const auto weak = sessions[account->current()];
		const auto session = weak.get();
		const auto profile = targets[target->current()];
		if (*busy || !session) {
			return;
		} else if (!QFileInfo(profile.path).isDir()) {
			box->showToast(tr::fresh_ProfileOpenFailed(tr::now));
			return;
		} else if (FreshProfiles::Running(profile)) {
			box->showToast(tr::fresh_TdataMoveRunning(tr::now));
			return;
		}
		CheckCurrentPasscode(box, current, error, busy, [=] {
			const auto session = weak.get();
			const auto warning = session
				? Wallet::WalletLossWarning(
					Wallet::WalletLossOnLogout(&session->account()))
				: QString();
			if (warning.isEmpty()) {
				start(weak, profile);
				return;
			}
			controller->show(Ui::MakeConfirmBox({
				.text = warning,
				.confirmed = crl::guard(box, [=](Fn<void()> close) {
					close();
					if (!*busy) {
						start(weak, profile);
					}
				}),
				.confirmText = tr::lng_gift_transfer_to_gifts_button(),
				.confirmStyle = &st::attentionBoxButton,
			}));
		});
	};
	if (current) {
		box->setFocusCallback([=] { current->setFocusFast(); });
	}
	box->addButton(
		tr::lng_gift_transfer_to_gifts_button(),
		submit,
		st::attentionBoxButton);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void ShowMoveBox(not_null<Window::SessionController*> controller) {
	auto targets = FreshProfiles::List();
	targets.erase(
		ranges::remove(targets, true, &Profile::current),
		end(targets));
	if (targets.empty()) {
		controller->showToast(tr::fresh_TdataMoveNoTarget(tr::now));
		return;
	}
	controller->show(Box(MoveBox, controller, std::move(targets)));
}

void BuildProfiles(SectionBuilder &builder) {
	builder.add([](const BuildContext &ctx) {
		v::match(ctx, [&](const WidgetContext &wctx) {
			SetupProfiles(wctx.container, wctx.controller);
		}, [&](const SearchContext &sctx) {
			sctx.entries->push_back({
				.id = u"ayu/profiles"_q,
				.title = tr::fresh_Profiles(tr::now),
				.keywords = { u"tdata"_q, u"profile"_q },
				.section = sctx.sectionId,
			});
		});
	});
	builder.addSkip();
	builder.addDivider();
}

void BuildExport(SectionBuilder &builder) {
	const auto controller = builder.controller();

	builder.addSkip();
	builder.addButton({
		.id = u"ayu/exportTdata"_q,
		.title = tr::fresh_TdataExport(),
		.icon = { &st::menuIconExport },
		.onClick = [=] {
			controller->show(Box(ExportBox, controller));
		},
		.keywords = { u"tdata"_q, u"export"_q },
	});
	builder.addButton({
		.id = u"ayu/moveTdata"_q,
		.title = tr::fresh_TdataMove(),
		.icon = { &st::menuIconShare },
		.onClick = [=] { ShowMoveBox(controller); },
		.keywords = { u"tdata"_q, u"move"_q, u"transfer"_q },
	});
	builder.addSkip();
}

const auto kMeta = BuildHelper({
	.id = FreshProfilesSection::Id(),
	.parentId = AyuMain::Id(),
	.title = &tr::fresh_Profiles,
	.icon = &st::menuIconAddAccount,
}, [](SectionBuilder &builder) {
	builder.addSkip();
	BuildProfiles(builder);
	BuildExport(builder);
});

} // namespace

rpl::producer<QString> FreshProfilesSection::title() {
	return tr::fresh_Profiles();
}

FreshProfilesSection::FreshProfilesSection(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void FreshProfilesSection::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kMeta.build);
	Ui::ResizeFitChild(this, content);
}

} // namespace Settings
