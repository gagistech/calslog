/*
calslog - Calories logging mobile applcation

Copyright (C) 2026-2026 Gagistech Oy <gagisechoy@gmail.com>

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <https://www.gnu.org/licenses/>.
*/

/* ================ LICENSE END ================ */

#include "application.hpp"

#include <charconv>
#include <iomanip>
#include <limits>
#include <stdexcept>
#include <system_error>

#include <fsif/native_file.hpp>
#include <ruis/res/tml.hpp>
#include <ruis/style/style_sheet.hpp>
#include <ruis/widget/group/overlay.hpp>
#include <tml/tree.hpp>
#include <utki/debug.hpp>

#if CFG_OS_NAME != CFG_OS_NAME_EMSCRIPTEN && CFG_OS_NAME != CFG_OS_NAME_ANDROID
#	include <clargs/parser.hpp>
#endif

#include "gui/gui.hpp"
#include "util/util.hpp"

using namespace std::string_literals;
using namespace std::string_view_literals;

using namespace calslog;

namespace {
constexpr auto screen_dims = r4::vector2<unsigned>(1116, 2484) / 3;
constexpr auto data_filename = "data.tml"sv;

// The interval at which the day-flip is checked, in milliseconds (once a minute).
constexpr auto day_flip_check_interval_ms = 60 * 1000;
} // namespace

application::application(
	bool windowed, //
	std::string_view res_path, //
	uint16_t probe_port
) :
	ruisapp::application({
		.name = "calslog"s //
	}),
	res_path(fsif::as_dir(res_path)),
	settings(this->directory.config),
	window(this->make_window(
		{.dims = screen_dims, //
		 .fullscreen = !windowed}
	))
#ifdef DEBUG
	, //
	probe_srv(probe_port)
#endif
{
	// Make sure the application data directory exists
	{
		fsif::native_file data_dir(this->directory.data);
		data_dir.make_dir();
	}

	if (fsif::native_file data_file(utki::cat(this->directory.data, data_filename)); data_file.exists()) {
		this->model = calslog::model::read(data_file);
	}

	// Make sure the history ends with the current log day: new entries are always
	// logged to the last day in the history. If the history is empty, or the
	// current log day is later than the last day (e.g. the app was left open across
	// a day boundary), push a fresh (empty) day for the current log day, prefilled
	// with the previous day's calorie goal. If the current log day is not later
	// than the last day (for example because a timezone change made the clock run
	// backwards) do not add a new day.
	this->push_new_day();

	// Persist the model to disk on every change. This is done eagerly (rather
	// than in a destructor) because on Android the OS frequently kills the
	// process without a clean C++ teardown (force-stop, swiping the app away
	// from recents, or memory pressure), so a destructor-based save would never
	// run and the data would be lost. Saving on every model change keeps the
	// data durable regardless of how the app is closed.
	this->model.model_changed_signal.connect([this]() {
		this->save();
	});

	// Set up a timer which, once a minute, checks whether the food-log "day" has
	// flipped over (i.e. the current time has crossed the configured day-flip
	// time). When it has, a fresh (empty) day is pushed onto the model's history
	// and the model change is announced, so the GUI refreshes to show the new day.
	{
		this->day_flip_timer = utki::make_shared<ruis::timer>( //
			this->window.gui.context.get().updater,
			[this](uint32_t) {
				if (this->push_new_day()) {
					this->model.model_changed_signal.emit();
				}

				// Re-arm the timer for the next check.
				this->day_flip_timer->stop();
				this->day_flip_timer->start(day_flip_check_interval_ms);
				utki::assert(this->day_flip_timer->is_running(), SL);
			}
		);
		this->day_flip_timer->start(0);
	}

	this->window.gui.context.get().window().close_handler = [this]() {
		this->quit();
	};

	// Close the topmost open dialog when the Escape key is pressed. Dialogs
	// register themselves via register_dialog() when they are shown.
	this->window.gui.default_key_handler = [this](const ruis::key_event& e) {
		if (e.action == ruis::button_action::press && e.combo.key == ruis::key::escape) {
			this->close_topmost_dialog();
		}
	};

	this->set_theme(this->settings.get().cur_theme);

	this->window.gui.context.get().loader().mount_res_pack(this->get_res_file(this->res_path));

	// Load localization according to the current settings
	this->load_language(this->settings.get().cur_language_index);

	auto c = make_root_widget(this->window.gui.context, this->window.get_insets());

	this->window.gui.set_root(c);
}

void application::load_language(size_t index)
{
	auto lng = settings_model::language_id_to_name_mapping.at(index).first;

	this->window.gui.context.get().localization.get() = ruis::localization(
		this->window.gui.context.get().loader().load<ruis::res::tml>(utki::cat("tml_localization_", lng)).get().forest
	);
	this->window.gui.get_root().reload();
}

void application::load_theme(ruis::theme theme)
{
	// Load the theme style sheet resource and set it as the context style,
	// like ruis touch test app's apply_theme() does.
	// The style values are shared with the widgets and reloaded in place,
	// so there is no need to rebuild the UI.
	auto style_res = this->window.gui.context.get().loader().load<ruis::res::tml>(ruis::to_resource_id(theme));
	this->window.gui.context.get().style().set(utki::make_shared<ruis::style_sheet>(style_res.get().forest));
}

bool application::push_new_day()
{
	const auto today = current_log_date(this->settings.get().day_flip_minutes);
	if (this->model.history.empty() || this->model.history.back().date < today) {
		const uint32_t goal =
			this->model.history.empty() ? model::default_day_goal_kcal : this->model.history.back().next_day_goal();
		this->model.history.push_back(model::day{.date = today, .day_goal_kcal = goal});
		return true;
	}
	return false;
}

void application::register_dialog(const utki::shared_ref<ruis::touch::dialog>& dialog)
{
	this->open_dialogs.push_back(utki::make_weak(dialog));
}

void application::close_topmost_dialog()
{
	// Walk the registry from the topmost dialog down, skipping entries whose
	// dialog has been destroyed (after being closed) or has already been closed
	// (removed from its parent), and close the first dialog that is still open.
	while (!this->open_dialogs.empty()) {
		auto dialog = this->open_dialogs.back().lock();
		this->open_dialogs.pop_back();
		if (!dialog || !dialog->parent()) {
			continue;
		}
		// pop the entry before closing so that a subsequent Escape press closes
		// the next dialog even if this one has not been removed yet.
		dialog->close();
		break;
	}
}

void application::save() noexcept
{
	try {
		fsif::native_file data_file(utki::cat(this->directory.data, data_filename));
		calslog::model::write(this->model, data_file);
	} catch (...) {
		utki::logcat_debug("ERROR: saving data failed");
	}
}

void application::on_loop()
{
#ifdef DEBUG
	// Execute the probe commands received by the probe server (if any).
	this->probe_srv.exec();
#endif
}

std::unique_ptr<application> calslog::make_application(
	std::string_view executable, //
	utki::span<std::string_view> args
)
{
	uint16_t probe_port = ruisapp::default_probe_port;
#if CFG_OS_NAME == CFG_OS_NAME_EMSCRIPTEN
	bool windowed = true;
	std::string res_path = "res/"s;
#elif CFG_OS_NAME == CFG_OS_NAME_ANDROID
	// On android the application is created by the ruisapp glue without any
	// command line arguments, and the resources are bundled in the APK assets.
	bool windowed = true;
	std::string res_path = "res/"s;
#else
	bool windowed = false;

	std::string res_path = []() {
		fsif::native_file local_share("/usr/local/share/calslog/"sv);

		if (local_share.exists()) {
			return local_share.path();
		}

		return "/usr/share/calslog/"s;
	}();

	clargs::parser p;

	p.add("window", "run in window mode", [&]() {
		windowed = true;
	});

	p.add("res-path", "resources path, default = /usr/share/calslog/", [&](std::string_view v) {
		res_path = v;
	});

#	ifdef DEBUG
	p.add("probe-port", "probe server TCP port, default = 12555", [&](std::string_view v) {
		unsigned long port_val = 0;

		const auto res = std::from_chars(v.data(), v.data() + v.size(), port_val);

		if (res.ec != std::errc{} || res.ptr != v.data() + v.size() || port_val == 0 ||
			port_val > std::numeric_limits<uint16_t>::max())
		{
			throw std::invalid_argument(utki::cat("invalid probe port: ", v));
		}

		probe_port = static_cast<uint16_t>(port_val);
	});
#	endif

	p.parse(args);
#endif

	return std::make_unique<application>(windowed, res_path, probe_port);
}
