p = 'NeoCSCP/platform/mac/mac_shell.hpp'
s = open(p).read()
old = '''  // True when the command line explicitly specified --backend / --render-backend.
  bool render_backend_overridden = false;'''
assert old in s
new = old + '''
  // The UI locale setting of the shell (TEM-0156): "system", "ja" or
  // "en", and whether it was explicitly specified.
  std::string ui_locale;
  bool ui_locale_overridden = false;
  // The system language to resolve "system" against (a BCP-47 string
  // such as "ja-JP").  Empty asks the system at startup.  The
  // verification harness sets it to make the resolution measurable.
  std::string system_language;'''
s = s.replace(old, new)
old = '''  std::string draw_method_request() const { return render_backend_requested_; }'''
assert old in s
new = old + '''

  // The UI locale of the shell (TEM-0156): the setting ("system" |
  // "ja" | "en") and the effective locale ("ja" | "en").
  const std::string& ui_locale_setting() const { return ui_locale_setting_; }
  const std::string& ui_locale() const { return ui_locale_; }
  Status set_ui_locale_setting(const std::string& setting);
  bool query_ui_locale_state(const std::string& command, bool* enabled,
                             bool* checked, bool* radio) const;'''
s = s.replace(old, new)
old = '''  std::string render_backend_requested_;'''
assert old in s
new = old + '''
  std::string ui_locale_setting_ = "system";
  std::string ui_locale_ = "en";'''
s = s.replace(old, new)
open(p, 'w').write(s)
print('shell hpp ok')

p = 'NeoCSCP/platform/mac/mac_shell.cpp'
s = open(p).read()
s = s.replace('#include "mac_switch.hpp"\n',
              '#include "mac_locale_appkit.hpp"\n#include "mac_strings.hpp"\n#include "mac_switch.hpp"\n', 1)

# Resolve the UI locale next to the render backend resolution.
old = '''    render_backend_requested_ = config_backend_norm;
    render_backend_source_ = "config";'''
if old not in s:
    # Find the actual resolution block.
    import re
    m = re.search(r'  render_backend_requested_ = [^\n]+\n  render_backend_source_ = "[^"]+";', s)
    print('resolution block:', m.group(0) if m else None)
    raise SystemExit(1)
new = old + '''
  }
  {
    // The UI locale (TEM-0156): the setting comes from the options
    // when overridden, else from the shell configuration; "system"
    // resolves against the system language.
    std::string setting = config_.ui_locale;
    if (options_.ui_locale_overridden) {
      std::string canonical;
      if (normalize_mac_ui_locale(options_.ui_locale, &canonical)) {
        setting = canonical;
      }
    }
    ui_locale_setting_ = setting;
    const std::string system_language = options_.system_language.empty()
                                            ? mac_system_preferred_language()
                                            : options_.system_language;
    ui_locale_ = mac_resolve_ui_locale(system_language, ui_locale_setting_);'''
s = s.replace(old, new)
open(p, 'w').write(s)
print('shell cpp part 1 ok')
