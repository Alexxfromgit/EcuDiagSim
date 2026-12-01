// Native, universal macOS 12+ wrapper for the data-only installer payload (install.run).
// Asks Install / Remove, runs the shared POSIX installer without blocking the UI (an
// indeterminate progress window stays responsive while large models are unpacked) and shows
// the installer's own message.
#import <Cocoa/Cocoa.h>

static void ShowResult(NSString *title, NSString *message, BOOL success)
{
    NSAlert *result = [[NSAlert alloc] init];
    result.messageText = title;
    result.informativeText = message.length ? message : @"The installer could not complete the operation.";
    result.alertStyle = success ? NSAlertStyleInformational : NSAlertStyleCritical;
    [result addButtonWithTitle:@"OK"];
    [result runModal];
}

int main(void)
{
    @autoreleasepool {
        NSApplication *application = [NSApplication sharedApplication];
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];
        [application activateIgnoringOtherApps:YES];
        NSString *name = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleDisplayName"] ?: @"EcuDiagSim Add-on";

        NSAlert *choice = [[NSAlert alloc] init];
        choice.messageText = name;
        choice.informativeText = @"Install this vehicle add-on for your account, or remove it. EcuDiagSim can remain open.";
        [choice addButtonWithTitle:@"Install"];
        [choice addButtonWithTitle:@"Remove"];
        [choice addButtonWithTitle:@"Cancel"];
        const NSModalResponse response = [choice runModal];
        if (response != NSAlertFirstButtonReturn && response != NSAlertSecondButtonReturn)
            return 0;
        const BOOL install = response == NSAlertFirstButtonReturn;

        NSString *script = [[NSBundle mainBundle] pathForResource:@"install" ofType:@"run"];
        if (!script) {
            ShowResult(@"Add-on operation failed", @"The installer payload is missing from this application.", NO);
            return 1;
        }
        // The installer's output goes to a private temporary file: no pipe can fill up.
        NSString *logPath = [NSTemporaryDirectory() stringByAppendingPathComponent:
            [NSString stringWithFormat:@"ecudiagsim-addon-%@.log", [NSUUID UUID].UUIDString]];
        [[NSFileManager defaultManager] createFileAtPath:logPath contents:nil
                                              attributes:@{NSFilePosixPermissions: @0600}];
        NSFileHandle *log = [NSFileHandle fileHandleForWritingAtPath:logPath];

        NSTask *task = [[NSTask alloc] init];
        task.executableURL = [NSURL fileURLWithPath:@"/bin/sh"];
        task.arguments = @[script, install ? @"--install" : @"--uninstall"];
        task.standardOutput = log;
        task.standardError = log;
        __block int status = 1;
        task.terminationHandler = ^(NSTask *finished) {
            status = finished.terminationStatus;
            // Runs on the main queue inside the modal session below. stopModal only takes effect
            // after the next event, which a dispatched block is not: abortModal ends it at once.
            dispatch_async(dispatch_get_main_queue(), ^{ [NSApp abortModal]; });
        };

        NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 380, 96)
                                                    styleMask:NSWindowStyleMaskTitled
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        panel.title = name;
        NSTextField *label = [NSTextField labelWithString:install ? @"Installing the add-on…" : @"Removing the add-on…"];
        label.frame = NSMakeRect(20, 56, 340, 20);
        NSProgressIndicator *bar = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(20, 24, 340, 20)];
        bar.style = NSProgressIndicatorStyleBar;
        bar.indeterminate = YES;
        [panel.contentView addSubview:label];
        [panel.contentView addSubview:bar];
        [panel center];

        NSError *error = nil;
        NSString *message = nil;
        if ([task launchAndReturnError:&error]) {
            [bar startAnimation:nil];
            [panel makeKeyAndOrderFront:nil];
            [NSApp runModalForWindow:panel];
            [panel orderOut:nil];
            [task waitUntilExit];
            message = [NSString stringWithContentsOfFile:logPath encoding:NSUTF8StringEncoding error:nil];
        } else {
            message = error.localizedDescription;
        }
        [log closeFile];
        [[NSFileManager defaultManager] removeItemAtPath:logPath error:nil];
        ShowResult(status == 0 ? @"Add-on ready" : @"Add-on operation failed", message, status == 0);
        return status;
    }
}
