// macOS services of the editor: NSOpenPanel for files, NSWorkspace for Finder and URLs.

#include "../editor_platform.h"

#import <Cocoa/Cocoa.h>

#if !__has_feature(objc_arc)
#error "editor_platform_mac.mm needs ARC (-fobjc-arc)"
#endif

namespace scbeats::platform
{

namespace
{

NSString* ToNs(const std::string& utf8)
{
    NSString* s = [NSString stringWithUTF8String:utf8.c_str()];
    return s ? s : @"";
}

/// "*.wav" -> "wav"; patterns without an extension ("*") allow every file.
NSArray<NSString*>* Extensions(const std::vector<std::string>& patterns)
{
    NSMutableArray<NSString*>* list = [NSMutableArray array];
    for (const std::string& p : patterns)
    {
        const size_t dot = p.rfind('.');
        if (dot == std::string::npos || dot + 1 >= p.size()) return nil;
        [list addObject:ToNs(p.substr(dot + 1))];
    }
    return list.count > 0 ? list : nil;
}

} // namespace

std::vector<std::string> PickFiles(void* nativeParent, const std::string& title, const std::string& filterName,
                                   const std::vector<std::string>& patterns, bool multiple, const std::string& initialUtf8Folder)
{
    (void)nativeParent;
    (void)filterName;
    std::vector<std::string> paths;
    @autoreleasepool
    {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = multiple ? YES : NO;
        panel.message = ToNs(title); // modern panels do not show the title
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        // allowedContentTypes needs macOS 11; the plugin runs on 10.15 too
        if (NSArray<NSString*>* ext = Extensions(patterns)) panel.allowedFileTypes = ext;
#pragma clang diagnostic pop
        if (!initialUtf8Folder.empty()) panel.directoryURL = [NSURL fileURLWithPath:ToNs(initialUtf8Folder) isDirectory:YES];

        // App-modal: the editor wants the answer synchronously (it is asked after a frame was drawn).
        NSWindow* hostWindow = [NSApp keyWindow];
        const NSModalResponse response = [panel runModal];
        [hostWindow makeKeyWindow]; // give the keyboard back to the window with the editor
        if (response != NSModalResponseOK) return paths;
        for (NSURL* url in panel.URLs)
        {
            const char* p = url.fileSystemRepresentation;
            if (p) paths.emplace_back(p);
        }
    }
    return paths;
}

bool OpenFolder(const std::string& utf8Path)
{
    @autoreleasepool
    {
        BOOL isDir = NO;
        NSString* path = ToNs(utf8Path);
        if (path.length == 0 || ![[NSFileManager defaultManager] fileExistsAtPath:path isDirectory:&isDir] || !isDir) return false;
        return [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:path isDirectory:YES]];
    }
}

void OpenUrl(const char* url)
{
    if (!url) return;
    @autoreleasepool
    {
        NSString* s = [NSString stringWithUTF8String:url];
        NSURL* u = s ? [NSURL URLWithString:s] : nil;
        if (u) [[NSWorkspace sharedWorkspace] openURL:u];
    }
}

} // namespace scbeats::platform
