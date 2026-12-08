// The system preferred language (TEM-0156).

#import <Foundation/Foundation.h>

#include "mac_locale_appkit.hpp"

namespace neo::mac {

std::string mac_system_preferred_language() {
  @autoreleasepool {
    NSArray<NSString*>* languages = [NSLocale preferredLanguages];
    if (languages.count == 0) return "";
    return std::string([languages.firstObject UTF8String]);
  }
}

}  // namespace neo::mac
