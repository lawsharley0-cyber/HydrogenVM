// "Boot into Android" (docs/ANDROID_ENVIRONMENT.md): Android's own framework comes with the app as one archive, made by
// tools/android_system/build.py --pack. Here it becomes the folder that ProcessConfig::androidSystem names.
#pragma once
#include <string>

namespace Hydrogen::Loader {

// Unpacks `archive` into `folder` and makes the apps in it ready (apps/<Name>.apk to apps/<Name>.app). False: the folder
// already has just this version. What was there stays until the new one is complete. Throws on a bad archive or a full disk.
bool installAndroidSystem(const std::string& archive, const std::string& folder);

} // namespace Hydrogen::Loader
