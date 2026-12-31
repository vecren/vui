@implementation VuiDesktopRequest
- (ffi::MacosWindow *)current {
    auto *window = owner_->data_;
    return window && window->is_active() && window->requests[@(id_)] == self ? window : nullptr;
}
- (void)stop {
    self.stopped = YES;
    if (activity_) {
        [NSProcessInfo.processInfo endActivity:activity_];
        [activity_ release];
        activity_ = nil;
    }
    if (location_) {
        location_.delegate = nil;
        [location_ stopUpdatingLocation];
        [location_ release];
        location_ = nil;
    }
    if (sheet_) {
        [sheet_.sheetParent endSheet:sheet_ returnCode:NSModalResponseCancel];
        [sheet_ release];
        sheet_ = nil;
    }
}
- (void)dealloc {
    [owner_ release];
    [super dealloc];
}
- (void)finish:(ffi::MacosStatus)status {
    auto *window = [self current];
    if (!window)
        return;
    [self retain];
    [window->requests removeObjectForKey:@(id_)];
    [self stop];
    window->callbacks.desktop(window->context, id_, { ffi::MacosUpdate::Finished, status });
    [self release];
}
- (void)locationManagerDidChangeAuthorization:(CLLocationManager *)manager {
    auto *window = [self current];
    if (!window || manager != location_)
        return;
    auto status = manager.authorizationStatus;
    if (status == kCLAuthorizationStatusNotDetermined)
        return;
    if (status != kCLAuthorizationStatusAuthorized) {
        [self finish:ffi::MacosStatus::Cancelled];
        return;
    }
    if (!started_) {
        started_ = YES;
        [manager startUpdatingLocation];
        window->callbacks.desktop(window->context, id_, { ffi::MacosUpdate::LocationStarted });
    }
}
- (void)locationManager:(CLLocationManager *)manager didFailWithError:(NSError *)error {
    if (manager != location_ || error.code == kCLErrorLocationUnknown)
        return;
    [self finish:error.code == kCLErrorDenied ? ffi::MacosStatus::Cancelled : ffi::MacosStatus::Failed];
}
- (void)locationManager:(CLLocationManager *)manager didUpdateLocations:(NSArray<CLLocation *> *)locations {
    auto *window = [self current];
    CLLocation *fix = locations.lastObject;
    if (!window || manager != location_ || !started_ || !fix || fix.horizontalAccuracy < 0 ||
        !CLLocationCoordinate2DIsValid(fix.coordinate))
        return;
    auto time = fix.timestamp.timeIntervalSince1970;
    if (last_ && (time <= last_ || time - last_ < seconds_))
        return;
    last_ = time;
    ffi::MacosDesktopUpdate update { ffi::MacosUpdate::Location };
    update.location = { fix.coordinate.latitude, fix.coordinate.longitude, fix.horizontalAccuracy, fix.altitude, fix.speed, fix.course, fix.verticalAccuracy >= 0, time > 0 ? uint64_t(time * 1e6) : 0 };
    window->callbacks.desktop(window->context, id_, update);
}
@end

namespace ffi {
namespace {
auto has_purpose(NSString *key) -> bool {
    NSString *value = [[NSBundle mainBundle] objectForInfoDictionaryKey:key];
    return [value isKindOfClass:[NSString class]] &&
           [value stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]].length;
}
auto has_location_purpose() -> bool {
    return has_purpose(@"NSLocationUsageDescription") && has_purpose(@"NSLocationWhenInUseUsageDescription");
}
auto begin_request(MacosWindow *window, uint64_t request) -> VuiDesktopRequest * {
    if (!window->can_request(request))
        return nil;
    auto *token = [[[VuiDesktopRequest alloc] init] autorelease];
    token->owner_ = [window->delegate retain];
    token->id_ = request;
    window->requests[@(request)] = token;
    return token;
}
auto utf8(NSString *text) -> MacosBytes {
    return bytes([text dataUsingEncoding:NSUTF8StringEncoding]);
}
} // namespace

auto macos_capabilities() -> MacosCapabilities {
    @autoreleasepool {
        MacosCapabilities result;
        result.notifications = notification_center() != nil;
        if (@available(macOS 14.0, *))
            result.screenshot = result.print_pdf = true;
        result.camera = has_purpose(@"NSCameraUsageDescription");
        result.microphone = has_purpose(@"NSMicrophoneUsageDescription");
        result.location = has_location_purpose();
        return result;
    }
}
auto macos_account(MacosWindow *window, uint64_t request) -> MacosStatus {
    @autoreleasepool {
        auto *token = begin_request(window, request);
        if (!token)
            return MacosStatus::Busy;
        auto login = utf8(NSUserName());
        if (login.size)
            window->callbacks.desktop(window->context, request, { MacosUpdate::Account, {}, login, utf8(NSFullUserName()) });
        [token finish:login.size ? MacosStatus::Success : MacosStatus::Failed];
        return MacosStatus::Success;
    }
}
auto macos_inhibit(MacosWindow *window, uint64_t request, bool suspend, bool idle, MacosBytes reason) -> MacosStatus {
    @autoreleasepool {
        NSActivityOptions options = NSActivityBackground;
        if (suspend)
            options |= NSActivityIdleSystemSleepDisabled;
        if (idle)
            options |= NSActivityIdleDisplaySleepDisabled;
        auto *token = begin_request(window, request);
        if (!token)
            return MacosStatus::Busy;
        token->activity_ = [[[NSProcessInfo processInfo] beginActivityWithOptions:options
                                                                           reason:reason.size ? native_string(reason) : @"Vui"] retain];
        if (!token->activity_) {
            [window->requests removeObjectForKey:@(request)];
            return MacosStatus::Failed;
        }
        window->callbacks.desktop(window->context, request, { MacosUpdate::Inhibited });
        return MacosStatus::Success;
    }
}
auto macos_device(MacosWindow *window, uint64_t request, bool camera) -> MacosStatus {
    @autoreleasepool {
        if (!has_purpose(camera ? @"NSCameraUsageDescription" : @"NSMicrophoneUsageDescription"))
            return MacosStatus::Unsupported;
        auto *token = begin_request(window, request);
        if (!token)
            return MacosStatus::Busy;
        [AVCaptureDevice requestAccessForMediaType:camera ? AVMediaTypeVideo : AVMediaTypeAudio
                                 completionHandler:^(BOOL allowed) {
                                   dispatch_async(dispatch_get_main_queue(), ^{
                                     [token finish:allowed ? MacosStatus::Success : MacosStatus::Cancelled];
                                   });
                                 }];
        return MacosStatus::Success;
    }
}
auto macos_location(MacosWindow *window, uint64_t request, unsigned accuracy, unsigned distance, unsigned seconds) -> MacosStatus {
    @autoreleasepool {
        if (!has_location_purpose())
            return MacosStatus::Unsupported;
        auto *token = begin_request(window, request);
        if (!token)
            return MacosStatus::Busy;
        token->seconds_ = seconds;
        auto *manager = token->location_ = [[CLLocationManager alloc] init];
        if (!manager) {
            [window->requests removeObjectForKey:@(request)];
            return MacosStatus::Failed;
        }
        const CLLocationAccuracy levels[] = { kCLLocationAccuracyThreeKilometers, kCLLocationAccuracyThreeKilometers, kCLLocationAccuracyKilometer, kCLLocationAccuracyHundredMeters, kCLLocationAccuracyNearestTenMeters, kCLLocationAccuracyBest };
        manager.desiredAccuracy = levels[accuracy];
        manager.distanceFilter = distance ? distance : kCLDistanceFilterNone;
        manager.delegate = token;
        if (manager.authorizationStatus == kCLAuthorizationStatusNotDetermined)
            [manager requestWhenInUseAuthorization];
        else
            [token locationManagerDidChangeAuthorization:manager];
        return MacosStatus::Success;
    }
}
void macos_deliver_screenshots(MacosWindow *window) {
    [window->screenshots release];
    window->screenshots = nil;
}
namespace {
void save_screenshot(VuiDesktopRequest *token, NSData *png, NSError *error) API_AVAILABLE(macos(14.0)) {
    auto *owner = [token current];
    if (!owner)
        return;
    NSURL *root = [NSFileManager defaultManager].temporaryDirectory;
    NSString *name = [[NSUUID UUID].UUIDString stringByAppendingPathExtension:@"png"];
    NSURL *url = [root URLByAppendingPathComponent:name];
    if (!png.length || !url || ![png writeToURL:url options:NSDataWritingWithoutOverwriting error:nil]) {
        [token finish:error.code == SCStreamErrorUserDeclined ? MacosStatus::Cancelled : MacosStatus::Failed];
        return;
    }
    if (!owner->screenshots)
        owner->screenshots = [[NSMutableArray alloc] init];
    [owner->screenshots addObject:url];
    owner->callbacks.desktop(owner->context, token->id_, { MacosUpdate::Screenshot, {}, utf8(url.absoluteString) });
    [token finish:MacosStatus::Success];
}
void capture_display(VuiDesktopRequest *token, CGDirectDisplayID screen, SCShareableContent *content, NSError *error) API_AVAILABLE(macos(14.0)) {
    if (![token current])
        return;
    SCDisplay *display = nil;
    for (SCDisplay *candidate in content.displays)
        if (candidate.displayID == screen) {
            display = candidate;
            break;
        }
    if (!display || error) {
        [token finish:error.code == SCStreamErrorUserDeclined ? MacosStatus::Cancelled : MacosStatus::Failed];
        return;
    }
    auto *filter = [[[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]] autorelease];
    auto *config = [[[SCStreamConfiguration alloc] init] autorelease];
    config.width = CGDisplayPixelsWide(screen);
    config.height = CGDisplayPixelsHigh(screen);
    config.showsCursor = NO;
    [SCScreenshotManager captureImageWithFilter:filter
                                  configuration:config
                              completionHandler:^(CGImageRef image, NSError *failure) {
                                @autoreleasepool {
                                    NSData *png = nil;
                                    if (image && !failure) {
                                        auto *bitmap = [[[NSBitmapImageRep alloc] initWithCGImage:image] autorelease];
                                        png = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@ {}];
                                    }
                                    dispatch_async(dispatch_get_main_queue(), ^{
                                      save_screenshot(token, png, failure);
                                    });
                                }
                              }];
}
} // namespace
auto macos_screenshot(MacosWindow *window, uint64_t request) -> MacosStatus {
    @autoreleasepool {
        if (@available(macOS 14.0, *)) {
            CGDirectDisplayID screen = [window->window.screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
            if (!screen)
                return MacosStatus::Failed;
            auto *token = begin_request(window, request);
            if (!token)
                return MacosStatus::Busy;
            [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                       onScreenWindowsOnly:YES
                                                         completionHandler:^(SCShareableContent *content, NSError *error) {
                                                           dispatch_async(dispatch_get_main_queue(), ^{
                                                             capture_display(token, screen, content, error);
                                                           });
                                                         }];
            return MacosStatus::Success;
        }
        return MacosStatus::Unsupported;
    }
}
namespace {
API_AVAILABLE(macos(14.0))
auto present_pdf(VuiDesktopRequest *token, NSString *job, NSData *data) -> MacosStatus {
    auto *window = [token current];
    if (!window || !window->window)
        return MacosStatus::Cancelled;
    if (window->window.attachedSheet || NSPrintOperation.currentOperation)
        return MacosStatus::Busy;
    if (!data)
        return MacosStatus::Failed;
    auto *document = [[[PDFDocument alloc] initWithData:data] autorelease];
    if (!document || document.isLocked || !document.allowsPrinting || !document.pageCount)
        return MacosStatus::InvalidArgument;
    NSPrintInfo *info = [[[NSPrintInfo sharedPrintInfo] copy] autorelease];
    NSPrintPanel *panel = [NSPrintPanel printPanel];
    if (!panel || !info)
        return MacosStatus::Failed;
    [panel beginSheetUsingPrintInfo:info
                           onWindow:window->window
                  completionHandler:^(NSPrintPanelResult result) {
                    if (![token current])
                        return;
                    [token->sheet_ release];
                    token->sheet_ = nil;
                    if (result != NSPrintPanelResultPrinted) {
                        [token finish:MacosStatus::Cancelled];
                        return;
                    }
                    if (NSPrintOperation.currentOperation) {
                        [token finish:MacosStatus::Busy];
                        return;
                    }
                    auto *operation = [document printOperationForPrintInfo:info scalingMode:kPDFPrintPageScaleDownToFit autoRotate:YES];
                    if (!operation) {
                        [token finish:MacosStatus::Failed];
                        return;
                    }
                    operation.jobTitle = job;
                    operation.showsPrintPanel = NO;
                    token->printing_ = YES;
                    [token finish:[operation runOperation] ? MacosStatus::Success : MacosStatus::Failed];
                  }];
    token->sheet_ = [window->window.attachedSheet retain];
    return MacosStatus::Success;
}
auto read_pdf(VuiDesktopRequest *token, int fd) -> NSData * {
    auto *data = [NSMutableData data];
    unsigned char buffer[65536];
    while (!token.stopped) {
        ssize_t count = read(fd, buffer, sizeof(buffer));
        if (count == 0)
            return data;
        if (count < 0) {
            if (errno == EINTR)
                continue;
            return nil;
        }
        [data appendBytes:buffer length:size_t(count)];
    }
    return nil;
}
} // namespace
auto macos_print(MacosWindow *window, uint64_t request, MacosBytes title, MacosBytes pdf, int fd) -> MacosStatus {
    @autoreleasepool {
        if (@available(macOS 14.0, *)) {
            if (window->window.attachedSheet || NSPrintOperation.currentOperation)
                return MacosStatus::Busy;
            NSString *job = native_string(title);
            if (!job)
                return MacosStatus::InvalidArgument;
            auto *token = begin_request(window, request);
            if (!token)
                return MacosStatus::Busy;
            if (fd < 0) {
                auto status = present_pdf(token, job, [NSData dataWithBytes:pdf.data length:pdf.size]);
                if (status != MacosStatus::Success)
                    [window->requests removeObjectForKey:@(request)];
                return status;
            }
            int owned = fcntl(fd, F_DUPFD_CLOEXEC, 0);
            if (owned < 0) {
                [window->requests removeObjectForKey:@(request)];
                return MacosStatus::Failed;
            }
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
              @autoreleasepool {
                  NSData *data = read_pdf(token, owned);
                  close(owned);
                  dispatch_async(dispatch_get_main_queue(), ^{
                    auto status = present_pdf(token, job, data);
                    if (status != MacosStatus::Success)
                        [token finish:status];
                  });
              }
            });
            return MacosStatus::Success;
        }
        return MacosStatus::Unsupported;
    }
}
} // namespace ffi
