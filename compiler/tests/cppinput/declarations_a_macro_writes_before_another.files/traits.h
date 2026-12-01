// A command's traits, a class template's specialization that a macro writes (OpenTTD's DEF_CMD_TRAIT).
#pragma once

template <int N>
struct Traits;

#define DEF_TRAIT(n_, proc_) \
	template <> \
	struct Traits<n_> \
	{ \
		static constexpr int number = n_; \
		static constexpr auto &proc = proc_; \
	};
