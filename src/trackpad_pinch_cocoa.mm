//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "platform_utils.h"

#import <Cocoa/Cocoa.h>

void install_trackpad_pinch()
{
    // GLFW does not report this event; the monitor receives it before GLFW's window does, and returns it unchanged
    [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskMagnify
                                          handler:^NSEvent *(NSEvent *event) {
                                            add_trackpad_pinch(1.f + (float)[event magnification]);
                                            return event;
                                          }];
}
