// RoomcutNowPlaying.m — MediaRemote helper, loaded by /usr/bin/perl.
//
// Resolves Apple's private MediaRemote.framework at runtime (via CFBundle) and
// exposes a tiny set of entry points that the perl launcher installs as XSUBs:
//
//   np_get     read Now Playing once, print one JSON line, exit
//   np_stream  print a JSON line on every Now Playing change (CFRunLoop)
//   np_artwork read artwork once, print one track-scoped JSON line, exit
//   np_queue   read previous/next queue metadata once, print JSON, exit
//   np_send    send an MRCommand (env ROOMCUT_NP_COMMAND)
//   np_seek    set elapsed time (env ROOMCUT_NP_POSITION_US, microseconds)
//   np_test    exit(0) if Now Playing is reachable, exit(1) otherwise
//
// The main Roomcut app never links MediaRemote; this private API stays isolated
// in the child perl process. The perl-loader technique is the one published by
// ungive/mediaremote-adapter (BSD-3-Clause) — see THIRD_PARTY_NOTICES.md — but
// this file is an independent implementation of it. Local display/control only —
// no network, no logging of metadata.
//
// SPDX-License-Identifier: Apache-2.0

#import <Foundation/Foundation.h>
#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <ImageIO/ImageIO.h>
#import "MediaRemote.h"

// Now Playing info dictionary keys (literal runtime keys).
static NSString *const kKeyTitle        = @"kMRMediaRemoteNowPlayingInfoTitle";
static NSString *const kKeyArtist       = @"kMRMediaRemoteNowPlayingInfoArtist";
static NSString *const kKeyAlbum        = @"kMRMediaRemoteNowPlayingInfoAlbum";
static NSString *const kKeyArtworkData  = @"kMRMediaRemoteNowPlayingInfoArtworkData";
static NSString *const kKeyArtworkMIME  = @"kMRMediaRemoteNowPlayingInfoArtworkMIMEType";
static NSString *const kKeyArtworkID    = @"kMRMediaRemoteNowPlayingInfoArtworkIdentifier";
static NSString *const kKeyDuration     = @"kMRMediaRemoteNowPlayingInfoDuration";
static NSString *const kKeyElapsedTime  = @"kMRMediaRemoteNowPlayingInfoElapsedTime";
static NSString *const kKeyTimestamp    = @"kMRMediaRemoteNowPlayingInfoTimestamp";
static NSString *const kKeyPlaybackRate = @"kMRMediaRemoteNowPlayingInfoPlaybackRate";

#pragma mark - Framework loading

static CFBundleRef gBundle = NULL;
static MRMediaRemoteGetNowPlayingInfo_t pGetInfo = NULL;
static MRMediaRemoteGetNowPlayingApplicationIsPlaying_t pIsPlaying = NULL;
static MRMediaRemoteGetNowPlayingApplicationPID_t pGetPID = NULL;
static MRMediaRemoteSendCommand_t pSendCommand = NULL;
static MRMediaRemoteSetElapsedTime_t pSetElapsed = NULL;
static MRMediaRemoteRegisterForNowPlayingNotifications_t pRegister = NULL;
static MRPlaybackQueueRequestCreateDefaultWithRange_t pCreateQueueRequestWithRange = NULL;
static MRPlaybackQueueRequestSetIncludeMetadata_t pQueueRequestSetIncludeMetadata = NULL;
static MRPlaybackQueueRequestSetIncludeInfo_t pQueueRequestSetIncludeInfo = NULL;
static MRMediaRemoteRequestNowPlayingPlaybackQueueSync_t pRequestQueue = NULL;
static MRPlaybackQueueGetRange_t pQueueGetRange = NULL;
static MRPlaybackQueueCopyContentItems_t pQueueCopyContentItems = NULL;
static MRPlaybackQueueGetContentItemAtOffset_t pQueueGetContentItemAtOffset = NULL;
static MRContentItemGetTitle_t pContentItemGetTitle = NULL;
static MRContentItemGetTrackArtistName_t pContentItemGetArtist = NULL;
static MRContentItemGetAlbumName_t pContentItemGetAlbum = NULL;
static MRContentItemGetDuration_t pContentItemGetDuration = NULL;
static MRContentItemGetIsCurrentlyPlaying_t pContentItemGetIsCurrent = NULL;

static void *symbol(const char *name) {
    return CFBundleGetFunctionPointerForName(
        gBundle, (__bridge CFStringRef)[NSString stringWithUTF8String:name]);
}

// Returns YES on success. Resolves only the symbols we actually use.
static BOOL loadFramework(void) {
    if (gBundle) return pGetInfo != NULL;
    NSURL *url = [NSURL fileURLWithPath:
        @"/System/Library/PrivateFrameworks/MediaRemote.framework"];
    gBundle = CFBundleCreate(kCFAllocatorDefault, (__bridge CFURLRef)url);
    if (!gBundle) return NO;
    pGetInfo    = (MRMediaRemoteGetNowPlayingInfo_t)symbol("MRMediaRemoteGetNowPlayingInfo");
    pIsPlaying  = (MRMediaRemoteGetNowPlayingApplicationIsPlaying_t)symbol("MRMediaRemoteGetNowPlayingApplicationIsPlaying");
    pGetPID     = (MRMediaRemoteGetNowPlayingApplicationPID_t)symbol("MRMediaRemoteGetNowPlayingApplicationPID");
    pSendCommand = (MRMediaRemoteSendCommand_t)symbol("MRMediaRemoteSendCommand");
    pSetElapsed = (MRMediaRemoteSetElapsedTime_t)symbol("MRMediaRemoteSetElapsedTime");
    pRegister   = (MRMediaRemoteRegisterForNowPlayingNotifications_t)symbol("MRMediaRemoteRegisterForNowPlayingNotifications");
    pCreateQueueRequestWithRange = (MRPlaybackQueueRequestCreateDefaultWithRange_t)symbol("MRPlaybackQueueRequestCreateDefaultWithRange");
    pQueueRequestSetIncludeMetadata = (MRPlaybackQueueRequestSetIncludeMetadata_t)symbol("MRPlaybackQueueRequestSetIncludeMetadata");
    pQueueRequestSetIncludeInfo = (MRPlaybackQueueRequestSetIncludeInfo_t)symbol("MRPlaybackQueueRequestSetIncludeInfo");
    pRequestQueue = (MRMediaRemoteRequestNowPlayingPlaybackQueueSync_t)symbol("MRMediaRemoteRequestNowPlayingPlaybackQueueSync");
    pQueueGetRange = (MRPlaybackQueueGetRange_t)symbol("MRPlaybackQueueGetRange");
    pQueueCopyContentItems = (MRPlaybackQueueCopyContentItems_t)symbol("MRPlaybackQueueCopyContentItems");
    pQueueGetContentItemAtOffset = (MRPlaybackQueueGetContentItemAtOffset_t)symbol("MRPlaybackQueueGetContentItemAtOffset");
    pContentItemGetTitle = (MRContentItemGetTitle_t)symbol("MRContentItemGetTitle");
    pContentItemGetArtist = (MRContentItemGetTrackArtistName_t)symbol("MRContentItemGetTrackArtistName");
    pContentItemGetAlbum = (MRContentItemGetAlbumName_t)symbol("MRContentItemGetAlbumName");
    pContentItemGetDuration = (MRContentItemGetDuration_t)symbol("MRContentItemGetDuration");
    pContentItemGetIsCurrent = (MRContentItemGetIsCurrentlyPlaying_t)symbol("MRContentItemGetIsCurrentlyPlaying");
    return pGetInfo != NULL;
}

#pragma mark - Payload

typedef NS_ENUM(NSInteger, PayloadKind) {
    PayloadKindMetadata,
    PayloadKindArtwork,
    PayloadKindFull,
    PayloadKindStream,   // metadata + artwork ONLY when the cover is new (diffed)
};

// np_stream diffing: the track key whose artwork we last EMITTED. The cover is a
// hundreds-of-KB base64 blob and the heaviest, last-arriving field; re-shipping it
// on every InfoDidChange floods the pipe and lags/spikes the consumer. So in stream
// mode we include it only when the track changes (or its art first appears).
static NSString *gStreamLastArtworkKey = nil;

static NSString *trackKeyForInfo(NSDictionary *info) {
    NSNumber *duration = info[kKeyDuration];
    return [NSString stringWithFormat:@"%@|%@|%.0f",
        info[kKeyTitle] ?: @"", info[kKeyArtist] ?: @"", duration.doubleValue];
}

// Which cover, not only which track: Safari on macOS 27 first publishes a page's
// artwork at full size and replaces it moments later, and a web player can swap
// covers within one track. The identifier is absent on older systems; the byte
// count stands in for it there.
static NSString *artworkKeyForInfo(NSDictionary *info, NSData *art) {
    id identifier = info[kKeyArtworkID];
    NSString *identity = [identifier isKindOfClass:NSString.class]
        ? identifier
        : [NSString stringWithFormat:@"%lu", (unsigned long)art.length];
    return [NSString stringWithFormat:@"%@|%@", trackKeyForInfo(info), identity];
}

// Covers up to this size go out exactly as received (Music, Spotify, macOS 26).
static const NSUInteger kArtworkPassThroughBytes = 512 * 1024;
// The app decodes the cover at up to this many pixels a side (downsampledImage).
static const int kArtworkMaxPixel = 1024;

// True when no pixel is see-through. WebKit's TIFF carries an alpha channel even
// for an opaque JPEG cover, so the channel's presence alone says nothing.
static BOOL imageIsOpaque(CGImageRef image) {
    CGImageAlphaInfo alpha = CGImageGetAlphaInfo(image);
    if (alpha == kCGImageAlphaNone || alpha == kCGImageAlphaNoneSkipFirst
        || alpha == kCGImageAlphaNoneSkipLast) return YES;
    size_t width = CGImageGetWidth(image), height = CGImageGetHeight(image);
    NSMutableData *pixels = [NSMutableData dataWithLength:width * height * 4];
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(pixels.mutableBytes, width, height, 8, width * 4,
                                                 space, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    if (!context) return NO;
    CGContextDrawImage(context, CGRectMake(0, 0, width, height), image);
    CGContextRelease(context);
    const uint8_t *bytes = pixels.bytes;
    for (size_t i = 3; i < pixels.length; i += 4) {
        if (bytes[i] != 255) return NO;
    }
    return YES;
}

static NSData *encodeImage(CGImageRef image, CFStringRef type, NSDictionary *props) {
    NSMutableData *out = [NSMutableData data];
    CGImageDestinationRef destination = CGImageDestinationCreateWithData(
        (__bridge CFMutableDataRef)out, type, 1, NULL);
    if (!destination) return nil;
    CGImageDestinationAddImage(destination, image, (__bridge CFDictionaryRef)props);
    BOOL ok = CGImageDestinationFinalize(destination);
    CFRelease(destination);
    return ok && out.length > 0 ? out : nil;
}

// Safari on macOS 27 hands MediaRemote the page's artwork as an uncompressed
// TIFF at its source size: 5.76 MB for a 1200 x 1200 cover, ~7.7 MB once base64
// encoded. A stream line that large was dropped whole by the app's line reader
// (1 MiB cap), and because the stream sends a cover only once per track it never
// came back. Downscale and recompress anything big: JPEG for an opaque cover,
// PNG when it really is transparent (so its edges don't turn into black bars the
// app would trim), JPEG anyway if that PNG would still be too large. Returns nil
// when the bytes cannot be decoded.
static NSData *compactArtwork(NSData *art, NSString **mime) {
    CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)art, NULL);
    if (!source) return nil;
    NSDictionary *options = @{
        (__bridge NSString *)kCGImageSourceCreateThumbnailFromImageAlways: @YES,
        (__bridge NSString *)kCGImageSourceCreateThumbnailWithTransform: @YES,
        (__bridge NSString *)kCGImageSourceThumbnailMaxPixelSize: @(kArtworkMaxPixel),
    };
    CGImageRef image = CGImageSourceCreateThumbnailAtIndex(source, 0, (__bridge CFDictionaryRef)options);
    CFRelease(source);
    if (!image) return nil;
    NSData *out = nil;
    if (!imageIsOpaque(image)) {
        out = encodeImage(image, CFSTR("public.png"), @{});
        if (out.length > kArtworkPassThroughBytes) out = nil;
        if (out) *mime = @"image/png";
    }
    if (!out) {
        out = encodeImage(image, CFSTR("public.jpeg"),
            @{(__bridge NSString *)kCGImageDestinationLossyCompressionQuality: @0.9});
        if (out) *mime = @"image/jpeg";
    }
    CGImageRelease(image);
    return out;
}

static NSDictionary *buildMetadataPayload(
    NSDictionary *info, BOOL hasPlaying, BOOL isPlaying, int pid
) {
    NSMutableDictionary *out = [NSMutableDictionary dictionary];
    id v;
    if ((v = info[kKeyTitle]))  out[@"title"]  = v;
    if ((v = info[kKeyArtist])) out[@"artist"] = v;
    if ((v = info[kKeyAlbum]))  out[@"album"]  = v;
    if ((v = info[kKeyDuration]) && [v isKindOfClass:NSNumber.class])
        out[@"duration"] = v;
    if ((v = info[kKeyElapsedTime]) && [v isKindOfClass:NSNumber.class])
        out[@"elapsedTime"] = v;
    if ((v = info[kKeyPlaybackRate]) && [v isKindOfClass:NSNumber.class])
        out[@"playbackRate"] = v;
    if ((v = info[kKeyTimestamp]) && [v isKindOfClass:NSDate.class])
        out[@"timestamp"] = @([(NSDate *)v timeIntervalSince1970]);
    out[@"trackKey"] = trackKeyForInfo(info);

    if (hasPlaying) out[@"playing"] = @(isPlaying);

    if (pid > 0) {
        out[@"pid"] = @(pid);   // lets the app bring the player forward
        NSRunningApplication *app =
            [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
        if (app.bundleIdentifier) out[@"bundleIdentifier"] = app.bundleIdentifier;
        if (app.localizedName)    out[@"appName"] = app.localizedName;
    }
    return out;
}

static NSDictionary *buildArtworkPayload(NSDictionary *info) {
    NSMutableDictionary *out = [NSMutableDictionary dictionary];
    out[@"trackKey"] = trackKeyForInfo(info);
    NSData *art = info[kKeyArtworkData];
    if ([art isKindOfClass:NSData.class] && art.length > 0) {
        id mime = info[kKeyArtworkMIME];
        if (art.length > kArtworkPassThroughBytes) {
            NSString *compactMime = nil;
            art = compactArtwork(art, &compactMime);
            mime = compactMime;
        }
        // An undecodable oversized cover is left out: the metadata on the same
        // line still has to arrive.
        if (art) {
            out[@"artworkData"] = [art base64EncodedStringWithOptions:0];
            if ([mime isKindOfClass:NSString.class]) out[@"artworkMimeType"] = mime;
        }
    }
    return out;
}

static void emitJSON(NSDictionary *payload) {
    NSError *err = nil;
    NSData *data = [NSJSONSerialization dataWithJSONObject:payload options:0 error:&err];
    if (!data) return;
    NSMutableData *line = [data mutableCopy];
    [line appendBytes:"\n" length:1];
    fwrite(line.bytes, 1, line.length, stdout);
    fflush(stdout);
}

// Fetches info + isPlaying + pid synchronously (with timeout). Returns the
// merged payload, or nil on failure/timeout.
static NSDictionary *fetchOnce(NSTimeInterval timeout, PayloadKind kind) {
    if (!loadFramework()) return nil;
    dispatch_queue_t q = dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0);
    dispatch_group_t group = dispatch_group_create();

    __block NSDictionary *info = nil;
    __block BOOL isPlaying = NO;
    __block BOOL hasPlaying = NO;
    __block int pid = -1;

    dispatch_group_enter(group);
    pGetInfo(q, ^(NSDictionary *information) {
        info = information;
        dispatch_group_leave(group);
    });

    if (pIsPlaying) {
        dispatch_group_enter(group);
        pIsPlaying(q, ^(BOOL playing) {
            isPlaying = playing;
            hasPlaying = YES;
            dispatch_group_leave(group);
        });
    }
    if (pGetPID) {
        dispatch_group_enter(group);
        pGetPID(q, ^(int p) {
            pid = p;
            dispatch_group_leave(group);
        });
    }

    long timedOut = dispatch_group_wait(
        group, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(timeout * NSEC_PER_SEC)));
    if (timedOut != 0) return nil;
    if (info.count == 0) {
        // No app is Now Playing any more: its window or tab was closed, or it
        // quit. MediaRemote announces that (InfoDidChange, IsPlayingDidChange)
        // with no info and pid 0 (measured 2026-10-06). Staying silent left the
        // app showing the last track as playing, its clock still counting.
        if (kind != PayloadKindMetadata && kind != PayloadKindStream) return nil;
        gStreamLastArtworkKey = nil;   // a track that comes back brings its cover again
        return @{ @"cleared": @YES, @"playing": @NO };
    }
    if (kind == PayloadKindArtwork) return buildArtworkPayload(info);
    NSDictionary *metadata = buildMetadataPayload(info, hasPlaying, isPlaying, pid);
    if (kind == PayloadKindMetadata) return metadata;
    if (kind == PayloadKindStream) {
        NSData *art = info[kKeyArtworkData];
        BOOL hasArt = [art isKindOfClass:NSData.class] && art.length > 0;
        NSString *artKey = hasArt ? artworkKeyForInfo(info, art) : nil;
        // Ship a cover only the first time we see it; otherwise emit lightweight
        // metadata so position/state updates stay cheap.
        if (hasArt && ![artKey isEqualToString:gStreamLastArtworkKey]) {
            gStreamLastArtworkKey = [artKey copy];
            NSMutableDictionary *full = [metadata mutableCopy];
            [full addEntriesFromDictionary:buildArtworkPayload(info)];
            return full;
        }
        return metadata;
    }
    NSMutableDictionary *full = [metadata mutableCopy];
    [full addEntriesFromDictionary:buildArtworkPayload(info)];
    return full;
}

static NSDictionary *fetchQueueOnce(NSTimeInterval timeout) {
    if (!loadFramework()
        || !pCreateQueueRequestWithRange
        || !pQueueRequestSetIncludeMetadata
        || !pRequestQueue
        || (!pQueueCopyContentItems && !pQueueGetContentItemAtOffset)
        || !pContentItemGetTitle
        || !pContentItemGetArtist
        || !pContentItemGetAlbum
        || !pContentItemGetDuration
        || !pContentItemGetIsCurrent) {
        return nil;
    }

    dispatch_queue_t q = dispatch_get_global_queue(QOS_CLASS_UTILITY, 0);
    dispatch_semaphore_t infoSemaphore = dispatch_semaphore_create(0);
    __block NSDictionary *info = nil;
    pGetInfo(q, ^(NSDictionary *information) {
        info = information;
        dispatch_semaphore_signal(infoSemaphore);
    });
    long infoTimedOut = dispatch_semaphore_wait(
        infoSemaphore,
        dispatch_time(DISPATCH_TIME_NOW, (int64_t)(timeout * NSEC_PER_SEC))
    );
    if (infoTimedOut != 0 || !info) return nil;

    NSNumber *queueIndexValue = info[kMRMediaRemoteNowPlayingInfoQueueIndex];
    NSNumber *queueCountValue = info[kMRMediaRemoteNowPlayingInfoTotalQueueCount];
    BOOL hasQueueIndex = [queueIndexValue isKindOfClass:NSNumber.class];
    NSInteger queueIndex = hasQueueIndex ? queueIndexValue.integerValue : NSNotFound;

    id request = nil;
    if (hasQueueIndex) {
        NSUInteger start = queueIndex > 0 ? (NSUInteger)queueIndex - 1 : 0;
        NSUInteger length = 3;
        if ([queueCountValue isKindOfClass:NSNumber.class]) {
            NSUInteger total = MAX(0, queueCountValue.integerValue);
            length = total > start ? MIN(3, total - start) : 0;
        }
        if (length > 0) {
            request = pCreateQueueRequestWithRange(NSMakeRange(start, length));
        }
    }
    if (!request) {
        request = pCreateQueueRequestWithRange(
            NSMakeRange((NSUInteger)(NSInteger)-1, 3)
        );
    }
    if (!request) return nil;
    pQueueRequestSetIncludeMetadata(request, YES);
    if (pQueueRequestSetIncludeInfo) pQueueRequestSetIncludeInfo(request, YES);

    dispatch_semaphore_t queueSemaphore = dispatch_semaphore_create(0);
    __block id playbackQueue = nil;
    __block NSError *queueError = nil;
    pRequestQueue(request, q, ^(id result, NSError *error) {
        playbackQueue = result;
        queueError = error;
        dispatch_semaphore_signal(queueSemaphore);
    });
    long queueTimedOut = dispatch_semaphore_wait(
        queueSemaphore,
        dispatch_time(DISPATCH_TIME_NOW, (int64_t)(timeout * NSEC_PER_SEC))
    );
    if (queueTimedOut != 0 || queueError || !playbackQueue) return nil;

    NSArray *items = pQueueCopyContentItems
        ? pQueueCopyContentItems(playbackQueue)
        : @[];
    NSRange responseRange = pQueueGetRange
        ? pQueueGetRange(playbackQueue)
        : NSMakeRange(NSNotFound, 0);

    NSInteger currentPosition = NSNotFound;
    for (NSUInteger index = 0; index < items.count; index++) {
        if (pContentItemGetIsCurrent(items[index])) {
            currentPosition = (NSInteger)index;
            break;
        }
    }
    NSInteger relativeLocation = (NSInteger)responseRange.location;
    if (currentPosition == NSNotFound
        && relativeLocation <= 0
        && relativeLocation + (NSInteger)items.count > 0) {
        currentPosition = -relativeLocation;
    }
    if (currentPosition == NSNotFound
        && hasQueueIndex
        && responseRange.location != NSNotFound
        && queueIndex >= (NSInteger)responseRange.location
        && queueIndex < (NSInteger)(responseRange.location + items.count)) {
        currentPosition = queueIndex - (NSInteger)responseRange.location;
    }
    NSMutableArray *output = [NSMutableArray arrayWithCapacity:2];
    for (NSNumber *offsetValue in @[@(-1), @(1)]) {
        NSInteger offset = offsetValue.integerValue;
        id item = pQueueGetContentItemAtOffset
            ? pQueueGetContentItemAtOffset(playbackQueue, offset)
            : nil;
        if (!item && currentPosition != NSNotFound) {
            NSInteger position = currentPosition + offset;
            if (position >= 0 && position < (NSInteger)items.count) {
                item = items[(NSUInteger)position];
            }
        }
        if (!item) continue;
        NSString *title = pContentItemGetTitle(item);
        if (![title isKindOfClass:NSString.class] || title.length == 0) continue;

        NSMutableDictionary *payload = [NSMutableDictionary dictionary];
        payload[@"relativeOffset"] = @(offset);
        payload[@"title"] = title;
        NSString *artist = pContentItemGetArtist(item);
        NSString *album = pContentItemGetAlbum(item);
        if ([artist isKindOfClass:NSString.class]) payload[@"artist"] = artist;
        if ([album isKindOfClass:NSString.class]) payload[@"album"] = album;
        double duration = pContentItemGetDuration(item);
        if (duration > 0) payload[@"duration"] = @(duration);
        [output addObject:payload];
    }
    return @{@"items": output};
}

#pragma mark - Entry points (installed as perl XSUBs)

// These are called by perl via dl_install_xsub. Perl passes XSUB args we ignore;
// declaring (void) and never reading them is safe on the C ABI.

void np_get(void) {
    @autoreleasepool {
        NSDictionary *payload = fetchOnce(5.0, PayloadKindFull);
        if (!payload) exit(1);
        emitJSON(payload);
        exit(0);
    }
}

void np_artwork(void) {
    @autoreleasepool {
        NSDictionary *payload = fetchOnce(5.0, PayloadKindArtwork);
        if (!payload) exit(1);
        emitJSON(payload);
        exit(0);
    }
}

void np_queue(void) {
    @autoreleasepool {
        NSDictionary *payload = fetchQueueOnce(5.0);
        if (!payload) exit(1);
        emitJSON(payload);
        exit(0);
    }
}

void np_test(void) {
    @autoreleasepool {
        if (!loadFramework()) exit(1);
        // A reachable Now Playing service returns a (possibly empty) dict
        // without erroring. Treat any non-timeout response as success.
        dispatch_queue_t q = dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0);
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        pGetInfo(q, ^(NSDictionary *information) {
            dispatch_semaphore_signal(sem);
        });
        long timedOut = dispatch_semaphore_wait(
            sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5.0 * NSEC_PER_SEC)));
        exit(timedOut == 0 ? 0 : 1);
    }
}

void np_send(void) {
    @autoreleasepool {
        if (!loadFramework() || !pSendCommand) exit(1);
        const char *cmd = getenv("ROOMCUT_NP_COMMAND");
        if (!cmd) exit(1);
        MRCommand command = (MRCommand)atoi(cmd);
        Boolean ok = pSendCommand(command, nil);
        // SendCommand dispatches asynchronously to mediaremoted; exiting
        // immediately can race the delivery. Give it a brief moment to land
        // (matches the adapter's post-send settle).
        [NSThread sleepForTimeInterval:0.2];
        exit(ok ? 0 : 1);
    }
}

void np_seek(void) {
    @autoreleasepool {
        if (!loadFramework() || !pSetElapsed) exit(1);
        const char *posUS = getenv("ROOMCUT_NP_POSITION_US");
        if (!posUS) exit(1);
        double seconds = atof(posUS) / 1.0e6;
        pSetElapsed(seconds);
        [NSThread sleepForTimeInterval:0.2];
        exit(0);
    }
}

void np_stream(void) {
    @autoreleasepool {
        if (!loadFramework()) exit(1);
        if (pRegister) {
            pRegister(dispatch_get_main_queue());
        }
        // Emit an initial snapshot so consumers don't wait for the first change.
        NSDictionary *initial = fetchOnce(5.0, PayloadKindStream);
        if (initial) emitJSON(initial);

        void (^onChange)(NSNotification *) = ^(NSNotification *note) {
            @autoreleasepool {
                // Info or artwork change → metadata + (diffed) artwork; play-state
                // change → metadata only. Never re-ships a cover it already sent.
                PayloadKind kind = [note.name isEqualToString:@"kMRMediaRemoteNowPlayingApplicationIsPlayingDidChangeNotification"]
                    ? PayloadKindMetadata
                    : PayloadKindStream;
                NSDictionary *payload = fetchOnce(5.0, kind);
                if (payload) emitJSON(payload);
            }
        };
        NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
        [nc addObserverForName:@"kMRMediaRemoteNowPlayingInfoDidChangeNotification"
                        object:nil queue:nil usingBlock:onChange];
        [nc addObserverForName:@"kMRMediaRemoteNowPlayingApplicationIsPlayingDidChangeNotification"
                        object:nil queue:nil usingBlock:onChange];
        // A cover that lands after the metadata is announced on its own (macOS 27:
        // Safari fetches the page's artwork after it starts playing).
        [nc addObserverForName:@"kMRPlaybackQueueContentItemArtworkChangedNotification"
                        object:nil queue:nil usingBlock:onChange];
        // Terminate cleanly if stdout closes (parent went away).
        signal(SIGPIPE, SIG_DFL);
        // Watchdog: if the parent app dies, we get reparented to launchd (ppid
        // becomes 1). Poll for that so a crashed app never leaks this child.
        pid_t startParent = getppid();
        dispatch_source_t wd = dispatch_source_create(
            DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
        dispatch_source_set_timer(wd, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC),
                                  2 * NSEC_PER_SEC, NSEC_PER_SEC);
        dispatch_source_set_event_handler(wd, ^{
            if (getppid() != startParent || getppid() == 1) {
                exit(0);
            }
        });
        dispatch_resume(wd);
        CFRunLoopRun();
        exit(0);
    }
}
