#pragma once
#import <Foundation/Foundation.h>
#include <string>

// The core has its texts as std::wstring, and here that is UTF-32.
inline std::wstring Wide(NSString* text)
{
    NSData* data = [text dataUsingEncoding:NSUTF32LittleEndianStringEncoding];
    return {static_cast<const wchar_t*>(data.bytes), data.length / sizeof(wchar_t)};
}

inline NSString* FromWide(const std::wstring& text)
{
    return [[NSString alloc] initWithBytes:text.data()
                                    length:text.size() * sizeof(wchar_t)
                                  encoding:NSUTF32LittleEndianStringEncoding];
}
