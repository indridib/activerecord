// ============================================================================
// hooks.h
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Lifecycle hooks of typed_model<T>: public member functions with fixed names, found at compile time
//

#pragma once

#include <cstdint>
#include <type_traits>

namespace ar {

/** One tag per lifecycle hook, for has_hook. A before_* hook may return bool; false cancels the operation. */
namespace hook {

struct before_validation {
	static constexpr bool can_cancel{ true };
	template <class T> using pointer = decltype(&T::before_validation);
	template <class T> static decltype(auto) call(T& self) { return self.before_validation(); }
};
struct after_validation {
	static constexpr bool can_cancel{ false };
	template <class T> using pointer = decltype(&T::after_validation);
	template <class T> static decltype(auto) call(T& self) { return self.after_validation(); }
};
struct before_save {
	static constexpr bool can_cancel{ true };
	template <class T> using pointer = decltype(&T::before_save);
	template <class T> static decltype(auto) call(T& self) { return self.before_save(); }
};
struct after_save {
	static constexpr bool can_cancel{ false };
	template <class T> using pointer = decltype(&T::after_save);
	template <class T> static decltype(auto) call(T& self) { return self.after_save(); }
};
struct before_create {
	static constexpr bool can_cancel{ true };
	template <class T> using pointer = decltype(&T::before_create);
	template <class T> static decltype(auto) call(T& self) { return self.before_create(); }
};
struct after_create {
	static constexpr bool can_cancel{ false };
	template <class T> using pointer = decltype(&T::after_create);
	template <class T> static decltype(auto) call(T& self) { return self.after_create(); }
};
struct before_update {
	static constexpr bool can_cancel{ true };
	template <class T> using pointer = decltype(&T::before_update);
	template <class T> static decltype(auto) call(T& self) { return self.before_update(); }
};
struct after_update {
	static constexpr bool can_cancel{ false };
	template <class T> using pointer = decltype(&T::after_update);
	template <class T> static decltype(auto) call(T& self) { return self.after_update(); }
};
struct before_destroy {
	static constexpr bool can_cancel{ true };
	template <class T> using pointer = decltype(&T::before_destroy);
	template <class T> static decltype(auto) call(T& self) { return self.before_destroy(); }
};
struct after_destroy {
	static constexpr bool can_cancel{ false };
	template <class T> using pointer = decltype(&T::after_destroy);
	template <class T> static decltype(auto) call(T& self) { return self.after_destroy(); }
};

} // namespace hook

namespace detail {

/** What hook_status() found for one hook name. */
enum class hook_result : std::uint8_t { absent, called, wrong_arguments, wrong_return, static_member, not_a_function };

// Access is checked here, in namespace-scope variable templates, which cannot be befriended: only public hooks count.
// hook_casts: &T::H converts to R (T::*)() or R (T::*)() const. hook_named: &T::H names one accessible member.
template <class H, class T, class R> constexpr bool hook_casts{ false };
template <class H, class T> constexpr bool hook_named{ false };

template <class T, class R>
constexpr bool hook_casts<hook::before_validation, T, R>{
	(requires { static_cast<R (T::*)()>(&T::before_validation); }) ||
	(requires { static_cast<R (T::*)() const>(&T::before_validation); })
};
template <class T> constexpr bool hook_named<hook::before_validation, T>{ (requires { &T::before_validation; }) };

template <class T, class R>
constexpr bool hook_casts<hook::after_validation, T, R>{
	(requires { static_cast<R (T::*)()>(&T::after_validation); }) ||
	(requires { static_cast<R (T::*)() const>(&T::after_validation); })
};
template <class T> constexpr bool hook_named<hook::after_validation, T>{ (requires { &T::after_validation; }) };

template <class T, class R>
constexpr bool hook_casts<hook::before_save, T, R>{ (requires { static_cast<R (T::*)()>(&T::before_save); }) ||
													(requires { static_cast<R (T::*)() const>(&T::before_save); }) };
template <class T> constexpr bool hook_named<hook::before_save, T>{ (requires { &T::before_save; }) };

template <class T, class R>
constexpr bool hook_casts<hook::after_save, T, R>{ (requires { static_cast<R (T::*)()>(&T::after_save); }) ||
												   (requires { static_cast<R (T::*)() const>(&T::after_save); }) };
template <class T> constexpr bool hook_named<hook::after_save, T>{ (requires { &T::after_save; }) };

template <class T, class R>
constexpr bool hook_casts<hook::before_create, T, R>{ (requires { static_cast<R (T::*)()>(&T::before_create); }) ||
													  (requires {
														  static_cast<R (T::*)() const>(&T::before_create);
													  }) };
template <class T> constexpr bool hook_named<hook::before_create, T>{ (requires { &T::before_create; }) };

template <class T, class R>
constexpr bool hook_casts<hook::after_create, T, R>{ (requires { static_cast<R (T::*)()>(&T::after_create); }) ||
													 (requires { static_cast<R (T::*)() const>(&T::after_create); }) };
template <class T> constexpr bool hook_named<hook::after_create, T>{ (requires { &T::after_create; }) };

template <class T, class R>
constexpr bool hook_casts<hook::before_update, T, R>{ (requires { static_cast<R (T::*)()>(&T::before_update); }) ||
													  (requires {
														  static_cast<R (T::*)() const>(&T::before_update);
													  }) };
template <class T> constexpr bool hook_named<hook::before_update, T>{ (requires { &T::before_update; }) };

template <class T, class R>
constexpr bool hook_casts<hook::after_update, T, R>{ (requires { static_cast<R (T::*)()>(&T::after_update); }) ||
													 (requires { static_cast<R (T::*)() const>(&T::after_update); }) };
template <class T> constexpr bool hook_named<hook::after_update, T>{ (requires { &T::after_update; }) };

template <class T, class R>
constexpr bool hook_casts<hook::before_destroy, T, R>{ (requires { static_cast<R (T::*)()>(&T::before_destroy); }) ||
													   (requires {
														   static_cast<R (T::*)() const>(&T::before_destroy);
													   }) };
template <class T> constexpr bool hook_named<hook::before_destroy, T>{ (requires { &T::before_destroy; }) };

template <class T, class R>
constexpr bool hook_casts<hook::after_destroy, T, R>{ (requires { static_cast<R (T::*)()>(&T::after_destroy); }) ||
													  (requires {
														  static_cast<R (T::*)() const>(&T::after_destroy);
													  }) };
template <class T> constexpr bool hook_named<hook::after_destroy, T>{ (requires { &T::after_destroy; }) };

template <class R, class H>
constexpr bool hook_return_allowed{ std::is_void_v<R> || (H::can_cancel && std::is_same_v<R, bool>)};

/**
 * Classifies hook H on model T without failing to compile: called, absent (also private, or an overload set with no
 * fitting zero-argument overload), or the reason a public member of that name cannot be a hook.
 */
template <class T, class H> consteval hook_result hook_status() {
	if constexpr (hook_casts<H, T, void> || (H::can_cancel && hook_casts<H, T, bool>)) {
		return hook_result::called;
	} else if constexpr (hook_named<H, T>) {
		using P = typename H::template pointer<T>;
		if constexpr (std::is_pointer_v<P> && std::is_function_v<std::remove_pointer_t<P>>) {
			return hook_result::static_member;
		} else if constexpr (std::is_member_object_pointer_v<P>) {
			return hook_result::not_a_function;
		} else if constexpr (std::is_invocable_v<P, T&>) {
			// A ref- or volatile-qualified function with an allowed return
			if constexpr (hook_return_allowed<std::invoke_result_t<P, T&>, H>) {
				return hook_result::wrong_arguments;
			} else {
				return hook_result::wrong_return;
			}
		} else {
			return hook_result::wrong_arguments;
		}
	} else {
		return hook_result::absent;
	}
}

/** Calls hook H on self if T has it; returns false only when a before_* hook returned false. */
template <class H, class T> bool run_hook(T& self) {
	constexpr hook_result status{ hook_status<T, H>() };
	static_assert(status != hook_result::wrong_arguments,
				  "a lifecycle hook must take no arguments and have no ref- or volatile-qualifier");
	static_assert(status != hook_result::wrong_return, "before_* hooks return void or bool; after_* hooks return void");
	static_assert(status != hook_result::static_member, "a lifecycle hook must be a non-static member function");
	static_assert(status != hook_result::not_a_function, "a lifecycle hook must be a member function");
	if constexpr (status != hook_result::called) {
		return true;
	} else if constexpr (std::is_same_v<decltype(H::call(self)), bool>) {
		return H::call(self);
	} else {
		H::call(self);
		return true;
	}
}

} // namespace detail

/** True when typed_model<T> calls hook H (an ar::hook tag); a misspelled or private hook is never called. */
template <class T, class H>
concept has_hook = detail::hook_status<T, H>() == detail::hook_result::called;

} // namespace ar
