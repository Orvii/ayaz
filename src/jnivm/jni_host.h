#ifndef MOCKTAIL_JNIVM_JNI_HOST_H_
#define MOCKTAIL_JNIVM_JNI_HOST_H_

#include <string>

namespace jnivm::internal {

// Host shell for the JNI VM. Environment variables and files are read here so
// the JNI VM and its pure core never touch IO directly.
std::string HostReadTextFile(const std::string& path);
std::string HostConfigRoot();
std::string HostLoadNormalizedCookieHeader();

}  // namespace jnivm::internal

#endif  // MOCKTAIL_JNIVM_JNI_HOST_H_
