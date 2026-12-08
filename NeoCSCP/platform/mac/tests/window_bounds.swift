// Prints the bounds of the windows of a process.
//   window_bounds <pid-or-name-substring>
// The first argument is a pid when it is a number, else a substring of the
// name of the owner of the window.
import CoreGraphics
import Foundation

let argument = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : ""
let pidFilter: Int? = Int(argument)
let nameFilter = pidFilter == nil ? argument.lowercased() : ""
let options: CGWindowListOption = [.optionOnScreenOnly, .excludeDesktopElements]
let list = CGWindowListCopyWindowInfo(options, kCGNullWindowID) as? [[String: Any]] ?? []
var found = 0
for window in list {
  let owner = (window[kCGWindowOwnerName as String] as? String) ?? ""
  let pid = window[kCGWindowOwnerPID as String] as? Int ?? -1
  let matches = pidFilter != nil ? pid == pidFilter : owner.lowercased().contains(nameFilter)
  if matches {
    let number = window[kCGWindowNumber as String] as? Int ?? -1
    let layer = window[kCGWindowLayer as String] as? Int ?? -1
    let bounds = window[kCGWindowBounds as String] as? [String: Any] ?? [:]
    let width = bounds["Width"] as? Double ?? 0
    let height = bounds["Height"] as? Double ?? 0
    let x = bounds["X"] as? Double ?? 0
    let y = bounds["Y"] as? Double ?? 0
    print("owner=\(owner) pid=\(pid) window=\(number) layer=\(layer) bounds=\(Int(width))x\(Int(height)) at \(Int(x)),\(Int(y))")
    found += 1
  }
}
if found == 0 {
  print("no window found for '\(argument)'")
}
