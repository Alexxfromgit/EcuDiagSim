// Native, universal macOS 12+ wrapper for the data-only installer payload.
#import <Cocoa/Cocoa.h>

int main(void)
{
    @autoreleasepool {
        NSApplication *application = [NSApplication sharedApplication];
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSString *name = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleDisplayName"];
        NSAlert *choice = [[NSAlert alloc] init];
        choice.messageText = name ?: @"EcuDiagSim Add-on";
        choice.informativeText = @"Install this vehicle add-on for your account, or remove it. EcuDiagSim can remain open.";
        [choice addButtonWithTitle:@"Install"];
        [choice addButtonWithTitle:@"Remove"];
        [choice addButtonWithTitle:@"Cancel"];
        [application activateIgnoringOtherApps:YES];
        NSModalResponse response = [choice runModal];
        if (response != NSAlertFirstButtonReturn && response != NSAlertSecondButtonReturn) return 0;
        NSURL *script = [[NSBundle mainBundle] URLForResource:@"install" withExtension:@"run"];
        NSTask *task = [[NSTask alloc] init];
        task.executableURL = [NSURL fileURLWithPath:@"/bin/sh"];
        task.arguments = @[script.path ?: @"", response == NSAlertSecondButtonReturn ? @"--uninstall" : @"--install"];
        NSPipe *pipe = [NSPipe pipe];
        task.standardOutput = pipe;
        task.standardError = pipe;
        NSError *error = nil;
        BOOL started = [task launchAndReturnError:&error];
        NSString *message = error.localizedDescription;
        int status = 1;
        if (started) {
            NSData *data = [[pipe fileHandleForReading] readDataToEndOfFile];
            [task waitUntilExit];
            status = task.terminationStatus;
            message = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        }
        NSAlert *result = [[NSAlert alloc] init];
        result.messageText = status == 0 ? @"Add-on ready" : @"Add-on operation failed";
        result.informativeText = message.length ? message : @"The installer could not complete the operation.";
        result.alertStyle = status == 0 ? NSAlertStyleInformational : NSAlertStyleCritical;
        [result addButtonWithTitle:@"OK"];
        [result runModal];
        return status;
    }
}
