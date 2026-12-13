#ifndef BRISA_EDITOR_I18N_LOCAL_HPP
#define BRISA_EDITOR_I18N_LOCAL_HPP

#include "base.hpp"

namespace editor {

/* Resolves Brisa Notepad's shared data directory (/usr/share/editor/<subdir> or dev tree). */
ui::String resolve_app_share_dir(const char *subdir);

/* Registers an additional locale catalog directory (<dir>/<lang>.lang). */
void register_locale_dir(const char *dir);

/* Sets the active editor UI locale ("en", "es", or any installed .lang catalog). */
void set_locale(const char *lang);

/* Returns the active normalized locale code (e.g. "en", "es"). */
const char *current_locale();

/* Returns true when the active locale is Spanish ("es"). */
bool is_spanish();

/* Looks up a translation key from loaded .lang catalogs (fallback: en -> raw key). */
const char *tr(const char *key);

/* Looks up key from loaded .lang catalogs, returning fallback when missing. */
const char *tr_or(const char *key, const char *fallback);

/* Formats a translated string containing {0}, {1}, {2} placeholders. */
ui::String tr_fmt(const char *key, const char *arg0, const char *arg1 = nullptr,
                  const char *arg2 = nullptr);

/* Convenience helper returning en or es literal based on the active locale. */
const char *loc_str(const char *en, const char *es);

} // namespace editor

#endif
