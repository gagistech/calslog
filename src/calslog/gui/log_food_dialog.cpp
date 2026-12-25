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

#include "log_food_dialog.hpp"

#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <ruis/widget/base/list_widget.hpp>
#include <ruis/widget/button/impl/rectangle_push_button.hpp>
#include <ruis/widget/group/overlay.hpp>
#include <ruis/widget/group/touch/context_menu.hpp>
#include <ruis/widget/group/touch/dialog.hpp>
#include <ruis/widget/input/impl/rectangle_text_field.hpp>
#include <ruis/widget/input/labeled_text_field.hpp>
#include <ruis/widget/label/gap.hpp>
#include <ruis/widget/label/padding.hpp>
#include <ruis/widget/label/text.hpp>
#include <ruis/widget/widget.hpp>
#include <utki/string.hpp>
#include <utki/unicode.hpp>
#include <utki/unique_ref.hpp>

#include "../application.hpp"
#include "../model/model.hpp"

#include "style.hpp"
#include "util.hpp"

using namespace std::string_literals;
using namespace std::string_view_literals;
using namespace ruis::length_literals;

namespace {

// Returns the given string, or U"?" if it is empty.
std::u32string or_unknown(std::u32string_view s)
{
	return s.empty() ? std::u32string(U"?") : std::u32string(s);
}

// Returns a lower-cased copy of the given UTF-32 string (only ASCII letters are
// folded). Used for the case-insensitive food name search of the log food dialog.
std::u32string to_lower_ascii(std::u32string_view s)
{
	std::u32string result;
	result.reserve(s.size());
	for (auto ch : s) {
		if (ch >= U'A' && ch <= U'Z') {
			ch = char32_t((ch - U'A') + U'a');
		}
		result.push_back(ch);
	}
	return result;
}

// A ruis::list_provider which provides the widgets of the "automatic food lookup"
// drop down of the log food dialog. It displays the names of the foods matching
// the current search query (a copy of the matches is kept, so the drop down
// remains valid even if the model changes afterwards). Each item is a text label
// with the food name, styled like a context menu item (this single provider backs
// the food lookup drop down).
class food_lookup_provider : public ruis::list_provider
{
public:
	food_lookup_provider(
		const utki::shared_ref<ruis::context>& context, //
		utki::shared_ref<std::vector<calslog::model::food>> foods
	) :
		ruis::list_provider(context), //
		foods(std::move(foods))
	{}

	size_t count() const noexcept override
	{
		return this->foods.get().size();
	}

	utki::shared_ref<ruis::widget> get_widget(size_t index) const override
	{
		const auto& style = this->context.get().style();
		// clang-format off
		return calslog::m::padding(this->context,
			{
				.layout_params{
					.dims = {ruis::dim::max, ruis::dim::min}
				},
				.params{
					.container{
						.layout = ruis::layout::pile
					},
					.specific{
						.borders = {style.get_len_gap()}
					}
				}
			},
			{
				calslog::m::text(this->context,
					{
						.layout_params{
							.dims = {ruis::dim::min, ruis::dim::min},
							.align = {ruis::align::front, ruis::align::front}
						},
						.params{ .text_string{
							.color = style.get_color_text()
						 } }
					},
					ruis::string(this->foods.get()[index].name)
				)
			}
		);
		// clang-format on
	}

private:
	utki::shared_ref<std::vector<calslog::model::food>> foods;
};

} // namespace

namespace calslog {

void show_log_food_dialog(ruis::widget& owner_widget, size_t edit_entry_index)
{
	auto& c = owner_widget.context;

	auto& olay = owner_widget.get_ancestor<ruis::overlay>();

	// In edit mode the dialog opens prefilled with the given entry and its primary
	// button reads "Save" and updates that entry in place; otherwise (add mode) it
	// opens empty and appends a new entry to today.
	const bool is_editing = edit_entry_index != std::numeric_limits<size_t>::max();
	model::entry editing_entry{};
	if (is_editing) {
		editing_entry = application::inst().model.today().entries.at(edit_entry_index);
	}

	// Helper to create a push button with a localized caption and the given color.
	auto make_button = [&c](std::string_view text_loc_id, ruis::styled<ruis::color> color) {
		// clang-format off
		return m::rectangle_push_button(c,
			{
				.layout_params{
					.dims = {ruis::dim::fill, ruis::dim::min},
					.weight = 1
				},
				.params{
					.rectangle_button{
						.specific{
							.unpressed_color = color
						}
					}
				}
			},
			{
				m::text(c, {}, c.get().localization.get().get(text_loc_id))
			}
		);
		// clang-format on
	};

	// Create the primary button separately so we can reference it in the validator
	// below. Its caption is "Save" when editing an existing entry, otherwise "Add".
	auto add_button = make_button(is_editing ? "save_button"sv : "add_button"sv, c.get().style().get_color_special());
	auto cancel_button = make_button("cancel_button"sv, c.get().style().get_color_primary());

	// The Cancel button closes the dialog.
	cancel_button.get().click_handler = [](ruis::push_button& b) {
		b.get_ancestor<ruis::touch::dialog>().close();
	};

	// Helper to create a labeled text field with a localized label and hint.
	// An optional input filter may be provided to restrict what can be typed.
	auto make_field = [&c](
						  std::string_view label_loc_id, //
						  std::string_view hint_loc_id,
						  std::function<bool(std::u32string_view, size_t, size_t, std::u32string_view)> filter = {}, //
						  ruis::string initial = {}, //
						  int weight = -1 //
					  ) {
		return m::labeled_text_field(
			c,
			{
				.layout_params{.dims = {ruis::dim::fill, ruis::dim::min},.weight = weight                                                               },
				.params{
							   .label{.string = c.get().localization.get().get(label_loc_id)},
							   .text_input{.specific{.hint = c.get().localization.get().get(hint_loc_id), .filter = filter}}}
        },
			initial
		);
	};

	// Helper to create a gap with the standard vertical spacing
	auto make_vert_gap = [&c]() {
		return m::gap(c, {.layout_params{.dims = {ruis::dim::fill, c.get().style().get_len_gap()}}});
	};

	// Helper to create a horizontal gap (used to separate the dialog buttons)
	auto make_hori_gap = [&c]() {
		return m::gap(c, {.layout_params{.dims = {c.get().style().get_len_gap(), ruis::dim::fill}}});
	};

	// Factory that creates an input filter restricting a field to a positive integer
	// of at most `max_digits` digits. The filter is stateless, so the produced
	// std::function can be copied into each field that needs it.
	auto make_numeric_filter = [](size_t max_digits) {
		return [max_digits](
				   std::u32string_view original,
				   size_t replace_start,
				   size_t replace_end,
				   std::u32string_view to_insert
			   ) -> bool {
			for (auto ch : to_insert) {
				if (ch < U'0' || ch > U'9') {
					return false;
				}
			}
			// Limit the resulting string to at most max_digits digits. The result is
			// the original string with the [replace_start, replace_end) range replaced
			// by to_insert.
			const size_t result_length = original.size() - (replace_end - replace_start) + to_insert.size();
			return result_length <= max_digits;
		};
	};
	// Factory that creates an input filter restricting a field to a decimal number
	// with at most 2 digits before the dot and at most 2 digits after it. The dot is
	// the only allowed non-digit character and may appear at most once.
	auto make_decimal_filter = []() {
		return [](std::u32string_view original, size_t replace_start, size_t replace_end, std::u32string_view to_insert
			   ) -> bool {
			// Only digits and at most one dot may be inserted.
			size_t dots_in_insert = 0;
			for (auto ch : to_insert) {
				if (ch == U'.') {
					++dots_in_insert;
				} else if (ch < U'0' || ch > U'9') {
					return false;
				}
			}
			if (dots_in_insert > 1) {
				return false;
			}
			// Build the resulting string: the original with [replace_start, replace_end)
			// replaced by to_insert, then validate the digit limits.
			std::u32string result;
			result.append(original.substr(0, replace_start));
			result.append(to_insert);
			result.append(original.substr(replace_end));
			size_t dots = 0;
			size_t digits_before = 0;
			size_t digits_after = 0;
			for (auto ch : result) {
				if (ch == U'.') {
					++dots;
				} else if (ch >= U'0' && ch <= U'9') {
					if (dots == 0) {
						++digits_before;
					} else {
						++digits_after;
					}
				}
			}
			if (dots > 1) {
				return false;
			}
			if (dots == 0) {
				return digits_before <= 2;
			}
			return digits_before <= 2 && digits_after <= 2;
		};
	};
	// Create the input fields as separate variables so that the validator below
	// can observe their text and control the enabled state of the Add button.
	auto food_name_field = make_field(
		"food_name"sv, //
		"food_name_hint"sv,
		{}, //
		is_editing ? ruis::string(editing_entry.name) : ruis::string{}
	);
	auto calories_field = make_field(
		"calories_per_100g"sv, //
		"calories_per_100g_hint"sv,
		make_numeric_filter(4), //
		is_editing ? ruis::string(utki::to_utf32(utki::to_string(editing_entry.kcal))) : ruis::string{}
	);
	auto mass_field = make_field(
		"mass_per_serving"sv, //
		"mass_per_serving_hint"sv,
		make_numeric_filter(4), //
		is_editing ? ruis::string(utki::to_utf32(utki::to_string(editing_entry.mass))) : ruis::string(U"100")
	);
	// The number of servings field is built manually (instead of make_field) so
	// that the field name is on its own row, and the (short) text input and the
	// row of preset buttons share the row below the name.
	auto num_servings_label = m::text(
		c,
		// clang-format off
		{
			.layout_params{
				.dims = {ruis::dim::fill, ruis::dim::min},
				.align = {ruis::align::front, ruis::align::center}
			},
			.params{ .text_string{
				.color = c.get().style().get_color_text()
			 } }
		},
		// clang-format on
		c.get().localization.get().get("log_food_dialog:num_servings"sv)
	);
	// The input has no clear (cross) button, since the preset buttons right next to
	// it already provide a quick way to change the value. Its fixed width is 0, so
	// the whole width comes from its weight (same as the preset buttons), and all
	// of them share the row's space equally.
	auto num_servings_input = m::rectangle_text_field(
		c,
		// clang-format off
		{
			.layout_params{
				.dims = {0_pp, ruis::dim::min},
				.weight = 1
			},
			.params{
				.text_input{
					.specific{
						.hint = c.get().localization.get().get("log_food_dialog:num_servings_hint"sv),
						.filter = make_decimal_filter()
					}
				},
				.text_field{
					.clear_button = false
				}
			}
		},
		// clang-format on
		is_editing ? ruis::string(utki::to_utf32(utki::to_string(editing_entry.pcs))) : ruis::string(U"1")
	);
	auto& pcs_input = num_servings_input.get().get_text_input();

	// Helper to create a small push button showing a number; pressing it sets the
	// number of pieces field to that number. Buttons use dim::max so they measure
	// at their natural (min) size but expand to share the remaining space equally.
	auto make_num_button = [&c, &pcs_input](std::u32string number) {
		// clang-format off
		auto button = m::rectangle_push_button(c,
			{
				.layout_params{
					.dims = {ruis::dim::max, ruis::dim::min},
					.weight = 1
				}
			},
			{
				m::text(c, {}, number)
			}
		);
		// clang-format on
		button.get().click_handler = [number, &pcs_input](ruis::push_button&) {
			pcs_input.set_string(number);
		};
		return button;
	};

	// Assemble the number of servings field: the field name on its own row, then a
	// row with the short text input followed right after it by the preset buttons.
	auto num_servings_field = m::column(
		c,
		// clang-format off
		{
			.layout_params{
				.dims = {ruis::dim::fill, ruis::dim::min}
			}
		},
		{
			std::move(num_servings_label),
			m::row(c,
				{
					.layout_params{
						.dims = {ruis::dim::fill, ruis::dim::min},
						.align = {ruis::align::front, ruis::align::center}
					}
				},
				{
					std::move(num_servings_input),
					m::gap(c, {.layout_params{.dims = {c.get().style().get_len_gap_small(), ruis::dim::fill}}}),
					make_num_button(std::u32string(U"0.5")), //
					m::gap(c, {.layout_params{.dims = {c.get().style().get_len_gap_small(), ruis::dim::fill}}}),
					make_num_button(std::u32string(U"2")), //
					m::gap(c, {.layout_params{.dims = {c.get().style().get_len_gap_small(), ruis::dim::fill}}}),
					make_num_button(std::u32string(U"3")), //
					m::gap(c, {.layout_params{.dims = {c.get().style().get_len_gap_small(), ruis::dim::fill}}}),
					make_num_button(std::u32string(U"4"))
				}
			)
		} // clang-format on
	);

	// Validator: the Add button is enabled only when all four fields are non-empty.
	// The fields and the button are owned by the dialog and outlive this function, so
	// it is safe to capture them by reference in the change handlers.
	auto& fn_input = food_name_field.get().get_text_input();
	auto& cal_input = calories_field.get().get_text_input();
	auto& mass_input = mass_field.get().get_text_input();

	// Recompute and apply the enabled state of the Add button.
	auto update_add_button_enabled = [&add_btn = add_button.get(), //
									  &fn_input,
									  &cal_input,
									  &mass_input,
									  &pcs_input]() //
	{
		const bool all_filled = //
			!fn_input.get_string().get().empty() && //
			!cal_input.get_string().get().empty() && //
			!mass_input.get_string().get().empty() && //
			!pcs_input.get_string().get().empty();
		add_btn.set_enabled(all_filled);
	};

	// The label showing the "XX pcs x YY g x ZZ kcal/100g" detail, in secondary
	// color and font size, placed right above the total kcal label.
	// The detail and total labels are right-aligned, so that they sit at the
	// right bottom of the dialog.
	auto detail_label = m::text(
		c,
		// clang-format off
		{
			.layout_params{
				.dims = {ruis::dim::min, ruis::dim::min},
				.align = {ruis::align::back, ruis::align::center}
			},
			.params{ .text_string{
				.color = c.get().style().get_color_text_secondary(),
				.font{
					.size = c.get().style().get_font_size_secondary()
				}
			 } }
    	},
		// clang-format on
		std::u32string{}
	);

	// The label showing the total kcal for the entered kcal/100g and mass.
	auto total_label = m::text(
		c,
		// clang-format off
		{
			.layout_params{
				.dims = {ruis::dim::min, ruis::dim::min},
				.align = {ruis::align::back, ruis::align::center}
			},
			.params{ .text_string{
				.color = c.get().style().get_color_text_special(),
				.specific{
					.style = ruis::res::font::style::bold
				}
			 } }
		},
		// clang-format on
		std::u32string{}
	);

	// Recompute and apply the detail and total labels from the current field values.
	// Total kcal = (entered kcal/100g) * (entered mass in grams per piece) *
	// (entered number of pieces) / 100. The total is rounded to the nearest
	// integer since fractions of kcal are not representative.
	auto update_labels = [c, //
							  & detail_lbl = detail_label.get(),
						  &total_lbl = total_label.get(),
						  &cal_input,
						  &mass_input,
						  &pcs_input]() //
	{
		const auto& pcs_str = pcs_input.get_string().get();
		const auto& mass_str = mass_input.get_string().get();
		const auto& cal_str = cal_input.get_string().get();

		const bool all_filled = !pcs_str.empty() && !mass_str.empty() && !cal_str.empty();

		detail_lbl.set_string(c.get()
								  .localization.get()
								  .get("entry_detail"sv)
								  .format({or_unknown(pcs_str), or_unknown(mass_str), or_unknown(cal_str)})
								  .string());

		std::u32string total_str;
		if (all_filled) {
			const float kcal_per_100g = to_float(cal_str);
			const float mass_g = to_float(mass_str);
			const float pcs = to_float(pcs_str);
			const auto total_kcal = uint32_t(std::round(kcal_per_100g * mass_g * pcs / 100.f));
			total_str = utki::to_utf32(std::to_string(total_kcal));
		} else {
			total_str = std::u32string(U"?");
		}
		total_lbl.set_string(c.get().localization.get().get("total_kcal"sv).format({total_str}).string());
	};

	// Recompute both the Add button enabled state and the labels on any field change.
	auto update_all = [update_add_button_enabled, update_labels]() //
	{
		update_add_button_enabled();
		update_labels();
	};

	// ---- Automatic food lookup -------------------------------------------------
	// As soon as the user types into the food name field, the foods whose names
	// contain the typed text (case-insensitively) are listed in a scrollable drop
	// down below the field, left-aligned with it; selecting an item prefills the
	// dialog fields.
	//
	// The drop down is a ruis context menu reused as a scrollable list of the
	// matching food names. Its state (the currently shown popup, if any) is kept
	// on the heap and captured by value in the text change handler, so that it
	// outlives this function.
	struct food_lookup_state {
		std::optional<utki::shared_ref<ruis::widget>> dropdown_popup;
	};

	auto lookup_state = utki::make_shared<food_lookup_state>();
	// The overlay and the food name field are captured as weak pointers (not shared): the
	// lambda below is stored inside the very food name field's text change handler, so a
	// shared reference to the field (or the overlay that contains it) would form a reference
	// cycle and the field could never be released when the dialog is closed.
	auto overlay_sp = utki::make_shared_from(olay);
	auto name_field_sp = food_name_field;
	auto overlay_weak = utki::make_weak(overlay_sp);
	auto name_field_weak = utki::make_weak(name_field_sp);

	// 'update_all' is captured here (even though it is not used directly by this lambda) so
	// that it is in scope for the nested on_item_click handler to capture.
	auto update_food_lookup =
		[lookup_state, overlay_weak, name_field_weak, &fn_input, &cal_input, &mass_input, update_all]() {
			// Resolve the weak references; bail out if the objects are gone by now.
			auto overlay = overlay_weak.lock();
			if (!overlay) {
				return;
			}
			auto name_field = name_field_weak.lock();
			if (!name_field) {
				return;
			}
			// Close the currently shown drop down, if any. The removal is posted to the UI
			// thread, so that the widget tree is not modified in the middle of the input
			// event that triggered this lookup (the rest of the app only changes the overlay
			// via post_to_ui_thread as well).
			if (lookup_state.get().dropdown_popup.has_value()) {
				auto old_popup = std::move(lookup_state.get().dropdown_popup.value());
				lookup_state.get().dropdown_popup.reset();
				overlay->context.get().post_to_ui_thread([old_popup]() mutable {
					auto& p = old_popup.get();
					if (p.parent()) {
						p.remove_from_parent();
					}
				});
			}
			const auto& query = fn_input.get_string().get();
			if (query.empty()) {
				return;
			}
			// Find all foods whose name contains the typed text (case-insensitively).
			const auto query_lower = to_lower_ascii(query);
			std::vector<model::food> matches;
			for (const auto& food : application::inst().model.foods) {
				if (to_lower_ascii(food.name).find(query_lower) != std::u32string::npos) {
					matches.push_back(food);
				}
			}
			if (matches.empty()) {
				return;
			}
			// Place the drop down below the food name field, left-aligned with it, and as wide
			// as the field so that the drop down's right edge lines up with the field's right
			// edge.
			auto& field = *name_field;
			const auto field_pos = field.get_pos_in_ancestor(ruis::vec2(0), overlay.get());
			const auto field_width = field.rect().d.x();
			// Build the drop down (a ruis context menu reused as a scrollable list).
			// clang-format off
		// The matched foods are shared between the list provider and the item click handler
		// (via a shared_ptr), so that the handler can prefill the fields from the very same
		// data that the list shows.
		auto matches_data = utki::make_shared<std::vector<model::food>>(std::move(matches));
		auto provider = utki::make_unique<food_lookup_provider>(overlay->context, matches_data);
		auto menu = ruis::touch::make::context_menu(
			overlay->context,
			{
				.layout_params{
					.dims = {ruis::dim(ruis::length::make_px(field_width)), ruis::dim::min} // match the field's width
				}, //
				.widget{}, //
				.params{
					.list{
						.provider = std::move(provider)
					}
				}
			}
		);
			// clang-format on
			// Selecting an item prefills the food name, the calories per 100g and the
			// mass fields with the chosen food's values. The text change handlers are
			// temporarily detached while the strings are set, because this handler runs
			// in the middle of a mouse button event and re-entering the handlers (which
			// would re-run the automatic lookup and re-layout the fields) is not safe
			// there; the button state and the total kcal labels are refreshed manually.
			menu.get().on_item_click = [&fn_input, &cal_input, &mass_input, update_all, matches_data](size_t index) {
				if (index >= matches_data.get().size()) {
					return;
				}
				const auto& food = matches_data.get()[index];
				auto& fn_handler = fn_input.text_change_handler;
				auto& cal_handler = cal_input.text_change_handler;
				auto& mass_handler = mass_input.text_change_handler;
				std::function<void(ruis::text_string_widget&)> fn_saved = std::move(fn_handler);
				std::function<void(ruis::text_string_widget&)> cal_saved = std::move(cal_handler);
				std::function<void(ruis::text_string_widget&)> mass_saved = std::move(mass_handler);
				fn_input.set_string(ruis::string(food.name));
				cal_input.set_string(utki::to_utf32(std::to_string(food.kcal)));
				mass_input.set_string(utki::to_utf32(std::to_string(food.mass)));
				fn_handler = std::move(fn_saved);
				cal_handler = std::move(cal_saved);
				mass_handler = std::move(mass_saved);
				update_all();
			};
			ruis::vec2 menu_pos;
			menu_pos.x() = field_pos.x();
			menu_pos.y() = field_pos.y() + field.rect().d.y();
			auto menu_widget = utki::shared_ref<ruis::widget>(menu);
			lookup_state.get().dropdown_popup = overlay->show_popup(std::move(menu_widget), menu_pos);
		};
	// -------------------------------------------------------------------------

	// Watch the text of each field and recompute the button enabled state and total on change.
	auto watch_field = [update_all](auto& input) {
		input.text_change_handler = [update_all](auto&) {
			update_all();
		};
	};
	// The food name field additionally triggers the automatic food lookup.
	fn_input.text_change_handler = [update_all, update_food_lookup](auto&) {
		update_all();
		update_food_lookup();
	};
	watch_field(cal_input);
	watch_field(mass_input);
	watch_field(pcs_input);

	// Set the initial state (all fields are empty -> the button is disabled and the total is 0).
	update_all();

	// The primary button commits the form: in add mode it appends a new entry to the
	// model's today entries, in edit mode it updates the entry being edited. It then
	// emits the model change signal and closes the dialog. The fields are owned by the
	// dialog and outlive this function, so it is safe to capture them by reference.
	add_button.get().click_handler =
		[&fn_input, &cal_input, &mass_input, &pcs_input, is_editing, edit_entry_index](ruis::push_button& b) {
			auto& app = application::inst();
			if (is_editing) {
				auto& e = app.model.today().entries.at(edit_entry_index);
				e.name = fn_input.get_string().get();
				e.pcs = to_float(pcs_input.get_string().get());
				e.mass = uint32_t(to_float(mass_input.get_string().get()));
				e.kcal = uint32_t(to_float(cal_input.get_string().get()));
			} else {
				app.model.today().entries.push_back(model::entry{
					.name = fn_input.get_string().get(),
					.pcs = to_float(pcs_input.get_string().get()),
					.mass = uint32_t(to_float(mass_input.get_string().get())),
					.kcal = uint32_t(to_float(cal_input.get_string().get()))
				});
			}
			app.model.model_changed_signal.emit();
			b.get_ancestor<ruis::touch::dialog>().close();
		};

	// Create the dialog with its content
	// clang-format off
	auto scroll_area = make_dialog_scroll_area(c,
		{
			m::text(c,
				{
					.params{ .text_string{
						.font{
							.size = c.get().style().get_font_size_title()
						}
					 } }
				},
				c.get().localization.get().get("log_food_dialog:title"sv)
			),
			make_vert_gap(),
			std::move(food_name_field),
			make_vert_gap(),
			std::move(calories_field),
			make_vert_gap(),
			std::move(mass_field),
			make_vert_gap(),
			std::move(num_servings_field),
			make_vert_gap(),
			std::move(detail_label),
			make_vert_gap(),
			std::move(total_label),
			make_vert_gap(),
			m::row(c,
				{
					.layout_params{
						.dims = {ruis::dim::fill, ruis::dim::min},
						.weight = 1,
						.align = {ruis::align::front, ruis::align::back}
					}
				},
				{
					std::move(cancel_button),
					make_hori_gap(),
					std::move(add_button)
				}
			)
		}
	);

	auto dialog = ruis::touch::make::dialog(c,
		{
			.layout_params{
				.dims = {ruis::dim::fill, ruis::dim::fill}
			}
		},
		{
			std::move(scroll_area)
		}
	);
	// clang-format on

	// Register the dialog so that it can be dismissed with the Escape key.
	application::inst().register_dialog(dialog);

	// Show the dialog, focus the first text input field, and put the cursor at the
	// end of its text on open.
	auto first_field = utki::make_shared_from(fn_input);
	c.get().post_to_ui_thread([olay = utki::make_shared_from(olay), dialog, first_field]() {
		olay.get().push_back(dialog);
		first_field.get().set_cursor_index(first_field.get().get_string().get().size());
	});
}

} // namespace calslog
