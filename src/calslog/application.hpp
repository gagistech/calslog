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

#pragma once

#include <cstdint>
#include <vector>

#include <ruis/util/timer.hpp>
#include <ruis/widget/group/touch/dialog.hpp>
#include <ruisapp/application.hpp>
#include <ruisapp/probe_server.hpp>
#include <utki/shared.hpp>

#include "model/model.hpp"

#include "settings.hpp"

namespace calslog {

class application : public ruisapp::application
{
public:
	const std::string res_path;

	calslog::model::root model;

	calslog::settings settings;

	ruisapp::window& window;

	// Timer which, once a minute, checks whether the food-log "day" has flipped
	// over (i.e. the current time crossed the configured day-flip time) and, if so,
	// pushes a fresh (empty) day onto the model's history.
	std::shared_ptr<ruis::timer> day_flip_timer;

	// Stack of currently open dialogs (the topmost dialog is the last element).
	// Used to close the topmost dialog when the Escape key is pressed. Dialogs
	// register themselves here when they are shown; entries whose dialog has been
	// destroyed (after being closed) are dropped lazily.
	std::vector<std::weak_ptr<ruis::touch::dialog>> open_dialogs;

	// When set, the next model_changed_signal emission is treated as a no-op for the
	// today-page entries list: the list is not rebuilt (notify_model_change() is
	// skipped) even though the signal is still emitted and the other dependents
	// (day total kcal, weight text) are refreshed. It is set when a row's flip switch
	// is toggled, because that only changes entry.enabled (which changes the day total,
	// but not the row count or any row's content), so rebuilding the list would also
	// destroy the just-clicked flip switch and interrupt its knob animation. The slot
	// that observes the signal consumes (clears) this flag.
	bool suppress_list_refresh_on_next_model_change = false;

#ifdef DEBUG
	// The probe server (debug builds only). It listens on a TCP port and executes
	// the received probe commands via this application's probe() method, which is
	// used to drive / inspect the GUI from an external tool.
	ruisapp::probe_server probe_srv;
#endif

	application(
		bool windowed, //
		std::string_view res_path, //
		uint16_t probe_port
	);

	application(const application&) = delete;
	application& operator=(const application&) = delete;
	application(application&&) = delete;
	application& operator=(application&&) = delete;
	~application() override = default;

	void save() noexcept;

	/**
	 * @brief Register a dialog so that it can be closed with the Escape key.
	 * The dialog is tracked with a weak pointer, so the entry is dropped lazily
	 * once the dialog is destroyed (after it has been closed).
	 * @param dialog - the dialog to register.
	 */
	void register_dialog(const utki::shared_ref<ruis::touch::dialog>& dialog);

	/**
	 * @brief Close the topmost registered open dialog, if any.
	 * Entries whose dialog has been destroyed or has already been closed (removed
	 * from its parent) are skipped and dropped from the registry.
	 */
	void close_topmost_dialog();

	/**
	 * @brief Make sure the model's history ends with the current log day.
	 * If the history is empty, or the current log day is later than the last
	 * day in the history, push a fresh (empty) day for the current log day,
	 * prefilled with the previous day's calorie goal (or the default goal if
	 * there is no previous day).
	 * @return True if a new day was pushed, false otherwise.
	 */
	bool push_new_day();

	/**
	 * @brief Load and activate the UI localization with the given index
	 * in settings_model::language_id_to_name_mapping and reload the UI.
	 */
	void load_language(size_t index);

	/**
	 * @brief Load and activate the given UI theme.
	 * The style values are shared with the widgets and reloaded in place,
	 * so the UI updates without a rebuild.
	 */
	void load_theme(ruis::theme theme);

	// Executes the probe commands received by the probe server; called once per
	// main loop iteration.
	void on_loop() override;

	static application& inst()
	{
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast, "here we are 100% sure the cast is safe")
		return static_cast<application&>(ruisapp::application::inst());
	}
};

std::unique_ptr<application> make_application(
	std::string_view executable, //
	utki::span<std::string_view> args
);

} // namespace calslog
