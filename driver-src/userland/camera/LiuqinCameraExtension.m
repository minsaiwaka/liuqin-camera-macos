// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 yzddMr6 and contributors. All rights reserved.
// Adapted from yzddmr6/onepluspad-2pro-macos ErhaiCameraExtension.m (BSD-2-Clause-Patent).

#import <AVFoundation/AVError.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreMediaIO/CoreMediaIO.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <IOKit/IOKitLib.h>
#import <IOKit/IOKitKeys.h>
#import <mach/mach_time.h>
#import <os/log.h>
#import <stdatomic.h>
#include <errno.h>
#include <unistd.h>

#include "LiuqinCameraStream.h"
#include <string.h>

static os_log_t gLog;
static void lqRecheckDevices(void);

enum {
  kLiuqinFormat720p420f = 0,
  kLiuqinFormatCount = 2,
};
enum {
  kLiuqinFps = 30,
  kLiuqinPoolBuffers = 6,
  kLiuqinTransportBuiltIn = 'bltn', // kIOAudioDeviceTransportTypeBuiltIn
};

typedef struct {
  io_connect_t conn;
  mach_vm_address_t ringAddr;
  mach_vm_size_t ringLen;
  LQHandle handle;
} LiuqinLiveSession;

typedef struct {
  uint32_t width;
  uint32_t height;
  OSType pixelFormat;
  int is420f;
} LiuqinFormatSpec;


static const LiuqinFormatSpec kFormats[kLiuqinFormatCount]={
    {1280,720,kCVPixelFormatType_420YpCbCr8BiPlanarFullRange,1},
    {1920,1080,kCVPixelFormatType_420YpCbCr8BiPlanarFullRange,1}
};
static io_connect_t lqOpen(void) {
  io_service_t service=IOServiceGetMatchingService(kIOMainPortDefault,IOServiceMatching(LIUQIN_CAMERA_SERVICE));
  io_connect_t c=0;
  if(service){
    if(IOServiceOpen(service,mach_task_self(),0,&c)!=KERN_SUCCESS)c=0;
    IOObjectRelease(service);
  }
  return c;
}
static uint32_t lqAvailable(void) {
  io_connect_t c=lqOpen();
  if(!c)return 0;
  LQHardware info={0};size_t bytes=sizeof(info);
  kern_return_t rc=IOConnectCallStructMethod(c,LQInfo,NULL,0,&info,&bytes);
  IOServiceClose(c);
  return rc==KERN_SUCCESS&&bytes==sizeof(info)&&info.version==LQVersion?(info.available&3u):0;
}
static uint64_t liuqinTicksToNs(uint64_t ticks)
{
  static mach_timebase_info_data_t tb = {0, 0};
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    mach_timebase_info(&tb);
  });
  if (!tb.denom) return ticks;
  return (uint64_t)(((__uint128_t)ticks * tb.numer) / tb.denom);
}

static NSDictionary *liuqinTimeDict(CMTime t)
{
  return CFBridgingRelease(CMTimeCopyAsDictionary(t, kCFAllocatorDefault));
}

static BOOL liuqinMakeFormatDescription(const LiuqinFormatSpec *spec, CMFormatDescriptionRef *outDesc)
{
  NSDictionary *ext = nil;
  if (spec->is420f) {
    ext = @{
      (__bridge NSString *)kCMFormatDescriptionExtension_ColorPrimaries :
          (__bridge NSString *)kCMFormatDescriptionColorPrimaries_ITU_R_709_2,
      (__bridge NSString *)kCMFormatDescriptionExtension_TransferFunction :
          (__bridge NSString *)kCMFormatDescriptionTransferFunction_sRGB,
      (__bridge NSString *)kCMFormatDescriptionExtension_YCbCrMatrix :
          (__bridge NSString *)kCMFormatDescriptionYCbCrMatrix_ITU_R_601_4,
    };
  }
  OSStatus st = CMVideoFormatDescriptionCreate(kCFAllocatorDefault, spec->pixelFormat,
                                               (int32_t)spec->width, (int32_t)spec->height,
                                               (__bridge CFDictionaryRef)ext, outDesc);
  return st == noErr && *outDesc != NULL;
}

static BOOL liuqinMakePool(const LiuqinFormatSpec *spec, CVPixelBufferPoolRef *outPool)
{
  NSDictionary *poolAttrs = @{
    (__bridge NSString *)kCVPixelBufferPoolMinimumBufferCountKey : @(kLiuqinPoolBuffers),
  };
  NSDictionary *pbAttrs = @{
    (__bridge NSString *)kCVPixelBufferPixelFormatTypeKey : @(spec->pixelFormat),
    (__bridge NSString *)kCVPixelBufferWidthKey : @(spec->width),
    (__bridge NSString *)kCVPixelBufferHeightKey : @(spec->height),
    (__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey : @{},
    (__bridge NSString *)kCVPixelBufferMetalCompatibilityKey : @YES,
  };
  CVReturn cvr = CVPixelBufferPoolCreate(kCFAllocatorDefault, (__bridge CFDictionaryRef)poolAttrs,
                                         (__bridge CFDictionaryRef)pbAttrs, outPool);
  return cvr == kCVReturnSuccess && *outPool != NULL;
}

static void liuqinAttachColorSpace(CVPixelBufferRef pb, int is420f)
{
  if (!is420f) return;
  CVBufferSetAttachment(pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2,
                        kCVAttachmentMode_ShouldPropagate);
  CVBufferSetAttachment(pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_sRGB,
                        kCVAttachmentMode_ShouldPropagate);
  CVBufferSetAttachment(pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_601_4,
                        kCVAttachmentMode_ShouldPropagate);
}

// ----------------------------------------------------------------------------- Stream Source

@interface LiuqinCameraStreamSource : NSObject <CMIOExtensionStreamSource>
@property(nonatomic, strong) CMIOExtensionStream *stream;
@property(nonatomic, readonly) uint32_t sensor;
- (instancetype)initWithLocalizedName:(NSString *)name
                             streamID:(NSUUID *)streamID
                               sensor:(uint32_t)sensor;
@end

@implementation LiuqinCameraStreamSource {
  uint32_t _sensor;
  NSArray<CMIOExtensionStreamFormat *> *_formats;
  CMFormatDescriptionRef _descs[kLiuqinFormatCount];
  CVPixelBufferPoolRef _pools[kLiuqinFormatCount];

  NSObject *_stateLock;
  NSUInteger _activeFormatIndex;
  CMTime _frameDuration;
  CMTime _maxFrameDuration;

  NSObject *_lifecycleLock;
  uint64_t _nextGen;
  _Atomic(uint64_t) _activeGen;
  dispatch_queue_t _captureQueue;
  dispatch_group_t _captureGroup;
}

@synthesize stream = _stream;
@synthesize sensor = _sensor;

- (instancetype)initWithLocalizedName:(NSString *)name
                             streamID:(NSUUID *)streamID
                               sensor:(uint32_t)sensor
{
  self = [super init];
  if (!self) return nil;
  _sensor = sensor;
  _stateLock = [NSObject new];
  _lifecycleLock = [NSObject new];
  _activeFormatIndex = kLiuqinFormat720p420f;
  _frameDuration = CMTimeMake(1, kLiuqinFps);
  _maxFrameDuration = CMTimeMake(1, kLiuqinFps);
  _nextGen = 0;
  atomic_init(&_activeGen, 0);

  dispatch_queue_attr_t qattr =
      dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0);
  _captureQueue = dispatch_queue_create("org.liuqin.camera.capture", qattr);
  _captureGroup = dispatch_group_create();

  NSMutableArray<CMIOExtensionStreamFormat *> *fmts = [NSMutableArray arrayWithCapacity:kLiuqinFormatCount];
  for (NSUInteger i = 0; i < kLiuqinFormatCount; ++i) {
    if (!liuqinMakeFormatDescription(&kFormats[i], &_descs[i]) || !liuqinMakePool(&kFormats[i], &_pools[i])) {
      os_log_error(gLog, "failed to create format/pool %lu", (unsigned long)i);
      return nil;
    }
    CMIOExtensionStreamFormat *fmt =
        [CMIOExtensionStreamFormat streamFormatWithFormatDescription:_descs[i]
                                                    maxFrameDuration:CMTimeMake(1, kLiuqinFps)
                                                    minFrameDuration:CMTimeMake(1, kLiuqinFps)
                                                 validFrameDurations:nil];
    [fmts addObject:fmt];
  }
  _formats = [fmts copy];
  _stream = [CMIOExtensionStream streamWithLocalizedName:name
                                                streamID:streamID
                                               direction:CMIOExtensionStreamDirectionSource
                                               clockType:CMIOExtensionStreamClockTypeHostTime
                                                  source:self];
  return self;
}

- (void)dealloc
{
  [self stopStreamAndReturnError:NULL];
  for (NSUInteger i = 0; i < kLiuqinFormatCount; ++i) {
    if (_descs[i]) CFRelease(_descs[i]);
    if (_pools[i]) CVPixelBufferPoolRelease(_pools[i]);
  }
}

- (NSArray<CMIOExtensionStreamFormat *> *)formats
{
  return _formats;
}

- (NSSet<CMIOExtensionProperty> *)availableProperties
{
  return [NSSet setWithObjects:
      CMIOExtensionPropertyStreamActiveFormatIndex,
      CMIOExtensionPropertyStreamFrameDuration,
      CMIOExtensionPropertyStreamMaxFrameDuration,
      nil];
}

- (CMIOExtensionStreamProperties *)streamPropertiesForProperties:(NSSet<CMIOExtensionProperty> *)properties
                                                           error:(NSError **)outError
{
  (void)outError;
  CMIOExtensionStreamProperties *p = [CMIOExtensionStreamProperties streamPropertiesWithDictionary:@{}];
  @synchronized(_stateLock) {
    if ([properties containsObject:CMIOExtensionPropertyStreamActiveFormatIndex])
      p.activeFormatIndex = @(_activeFormatIndex);
    if ([properties containsObject:CMIOExtensionPropertyStreamFrameDuration])
      p.frameDuration = liuqinTimeDict(_frameDuration);
    if ([properties containsObject:CMIOExtensionPropertyStreamMaxFrameDuration])
      p.maxFrameDuration = liuqinTimeDict(_maxFrameDuration);
  }
  return p;
}

- (BOOL)setStreamProperties:(CMIOExtensionStreamProperties *)streamProperties error:(NSError **)outError
{
  // Validate all requested properties before mutating any state so rejected calls stay atomic.
  BOOL setFmt = NO;
  NSUInteger nextFmt = 0;
  if (streamProperties.activeFormatIndex) {
    NSInteger idx = streamProperties.activeFormatIndex.integerValue;
    if (idx < 0 || idx >= kLiuqinFormatCount) {
      if (outError) {
        *outError = [NSError errorWithDomain:NSOSStatusErrorDomain code:paramErr userInfo:nil];
      }
      return NO;
    }
    setFmt = YES;
    nextFmt = (NSUInteger)idx;
  }
  BOOL setDur = NO;
  if (streamProperties.frameDuration) {
    CMTime d = CMTimeMakeFromDictionary((__bridge CFDictionaryRef)streamProperties.frameDuration);
    if (!CMTIME_IS_NUMERIC(d) || d.value <= 0 || d.timescale <= 0) {
      if (outError) {
        *outError = [NSError errorWithDomain:NSOSStatusErrorDomain code:paramErr userInfo:nil];
      }
      return NO;
    }
    setDur = YES;
  }
  BOOL setMaxDur = NO;
  if (streamProperties.maxFrameDuration) {
    CMTime d = CMTimeMakeFromDictionary((__bridge CFDictionaryRef)streamProperties.maxFrameDuration);
    if (!CMTIME_IS_NUMERIC(d) || d.value <= 0 || d.timescale <= 0) {
      if (outError) {
        *outError = [NSError errorWithDomain:NSOSStatusErrorDomain code:paramErr userInfo:nil];
      }
      return NO;
    }
    setMaxDur = YES;
  }

  NSMutableDictionary<CMIOExtensionProperty, CMIOExtensionPropertyState *> *changed = [NSMutableDictionary dictionary];
  const CMTime fixedDur = CMTimeMake(1, kLiuqinFps);
  @synchronized(_stateLock) {
    if (setFmt) {
      _activeFormatIndex = nextFmt;
      changed[CMIOExtensionPropertyStreamActiveFormatIndex] =
          [CMIOExtensionPropertyState propertyStateWithValue:@(_activeFormatIndex)];
    }
    if (setDur) {
      // Sensor live mode is fixed at 30 fps; clamp accepted requests to the supported hardware duration.
      _frameDuration = fixedDur;
      changed[CMIOExtensionPropertyStreamFrameDuration] =
          [CMIOExtensionPropertyState propertyStateWithValue:liuqinTimeDict(_frameDuration)];
    }
    if (setMaxDur) {
      _maxFrameDuration = fixedDur;
      changed[CMIOExtensionPropertyStreamMaxFrameDuration] =
          [CMIOExtensionPropertyState propertyStateWithValue:liuqinTimeDict(_maxFrameDuration)];
    }
  }
  if (changed.count) [self.stream notifyPropertiesChanged:changed];
  return YES;
}

- (BOOL)authorizedToStartStreamForClient:(CMIOExtensionClient *)client
{
  return client != nil && (lqAvailable() & (1u << _sensor)) != 0;
}

- (BOOL)isActiveGeneration:(uint64_t)gen
{
  return atomic_load(&_activeGen) == gen;
}

- (void)closeLiveSession:(LiuqinLiveSession *)s
{
  if (s->ringAddr) IOConnectUnmapMemory64(s->conn, LQMapping, mach_task_self(), s->ringAddr);
  if (s->handle.generation) IOConnectCallStructMethod(s->conn,LQStop,&s->handle,sizeof(s->handle),NULL,NULL);
  if (s->conn) IOServiceClose(s->conn);
  memset(s,0,sizeof(*s));
}

- (BOOL)openLiveSession:(LiuqinLiveSession *)s error:(NSError **)error
{
  s->conn = lqOpen();
  LQRequest request={LQVersion,_sensor};
  size_t n=sizeof(s->handle);
  kern_return_t kr=s->conn?IOConnectCallStructMethod(s->conn,LQStart,&request,sizeof(request),&s->handle,&n):kIOReturnNoDevice;
  if(kr==KERN_SUCCESS&&n==sizeof(s->handle)&&s->handle.generation&&s->handle.bytes&&s->handle.bytes<=LQMaxBytes){
    kr=IOConnectMapMemory64(s->conn,LQMapping,mach_task_self(),&s->ringAddr,&s->ringLen,kIOMapAnywhere|kIOMapReadOnly);
    if(kr==KERN_SUCCESS && s->ringAddr && s->ringLen>=s->handle.bytes && s->ringLen<=LQMaxBytes)return YES;
  }
  [self closeLiveSession:s];
  if(error)*error=[NSError errorWithDomain:NSPOSIXErrorDomain code:kr==kIOReturnBusy?EBUSY:ENODEV userInfo:nil];
  return NO;
}

- (BOOL)sendFrame:(LQFrame)f session:(const LiuqinLiveSession *)s generation:(uint64_t)gen first:(BOOL)first
           dropped:(BOOL)dropped time:(uint64_t)ns
{
  NSUInteger idx;
  @synchronized(_stateLock){idx=_activeFormatIndex;}
  const LiuqinFormatSpec *fmt=&kFormats[idx];
  CVPixelBufferRef p=NULL;
  NSDictionary *limit=@{(__bridge NSString *)kCVPixelBufferPoolAllocationThresholdKey:@(kLiuqinPoolBuffers)};
  if(CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(kCFAllocatorDefault,_pools[idx],(__bridge CFDictionaryRef)limit,&p)!=kCVReturnSuccess||!p)return NO;
  BOOL ok=NO;
  if(CVPixelBufferLockBaseAddress(p,0)==kCVReturnSuccess){
    if(CVPixelBufferGetPlaneCount(p)==2){
      size_t ys=CVPixelBufferGetBytesPerRowOfPlane(p,0),us=CVPixelBufferGetBytesPerRowOfPlane(p,1);
      ok=LQConvert(&s->handle,&f,_sensor,(const uint8_t *)s->ringAddr,s->ringLen,
                   CVPixelBufferGetBaseAddressOfPlane(p,0),ys,ys*CVPixelBufferGetHeightOfPlane(p,0),
                   CVPixelBufferGetBaseAddressOfPlane(p,1),us,us*CVPixelBufferGetHeightOfPlane(p,1),
                   fmt->width,fmt->height);
    }
    CVPixelBufferUnlockBaseAddress(p,0);
  }
  if(ok){
    liuqinAttachColorSpace(p,1);
    CMSampleTimingInfo tm={CMTimeMake(1,kLiuqinFps),CMTimeMake((int64_t)ns,1000000000),kCMTimeInvalid};
    CMSampleBufferRef sample=NULL;
    ok=CMSampleBufferCreateForImageBuffer(kCFAllocatorDefault,p,true,NULL,NULL,_descs[idx],&tm,&sample)==noErr&&sample;
    if(ok&&[self isActiveGeneration:gen]){
      CMIOExtensionStreamDiscontinuityFlags flags=first?CMIOExtensionStreamDiscontinuityFlagTime:CMIOExtensionStreamDiscontinuityFlagNone;
      if(dropped)flags|=CMIOExtensionStreamDiscontinuityFlagSampleDropped;
      [self.stream sendSampleBuffer:sample discontinuity:flags hostTimeInNanoseconds:ns];
    }
    if(sample)CFRelease(sample);
  }
  CVPixelBufferRelease(p);
  return ok;
}

- (void)captureLoopForGeneration:(uint64_t)gen initialSession:(LiuqinLiveSession)session
{
  uint64_t last=0,seq=0; unsigned timeouts=0, unsent=0;
  BOOL dropped=NO;
  while([self isActiveGeneration:gen]){
    @autoreleasepool {
      LQFrame f={0};
      size_t n=sizeof(f);
      kern_return_t kr=IOConnectCallStructMethod(session.conn,LQNext,&session.handle,sizeof(session.handle),&f,&n);
      if(kr==kIOReturnTimeout && ++timeouts<12){dropped=YES;continue;}
      if(kr!=KERN_SUCCESS||n!=sizeof(f)||f.ref.generation!=session.handle.generation||
         f.sensor!=_sensor||f.ref.slot>=LQSlots||f.ref.sequence<=seq)break;
      timeouts=0;
      uint64_t now=mach_absolute_time();
      uint64_t ns=liuqinTicksToNs(f.hostTicks&&f.hostTicks<=now?f.hostTicks:now);
      if(ns<=last)ns=last+1;
      BOOL gap=seq&&f.ref.sequence!=seq+1;
      seq=f.ref.sequence;
      BOOL sent=[self sendFrame:f session:&session generation:gen first:last==0 dropped:dropped||gap time:ns];
      if(sent)last=ns;
      dropped=!sent;
      if(IOConnectCallStructMethod(session.conn,LQRelease,&f.ref,sizeof(f.ref),NULL,NULL)!=KERN_SUCCESS)break;
      if(sent)unsent=0;
      else if(++unsent>=kLiuqinFps)break;
    }
  }
  [self closeLiveSession:&session];
  uint64_t expected=gen;
  // A stop request already cleared the generation. Only a spontaneous
  // failure should trigger rediscovery. Never wait on the capture queue.
  if(atomic_compare_exchange_strong(&_activeGen,&expected,0))lqRecheckDevices();
}

- (BOOL)startStreamAndReturnError:(NSError **)outError
{
  @synchronized(_lifecycleLock) {
    if (atomic_load(&_activeGen) != 0) return YES;
    LiuqinLiveSession session = {0};
    if (![self openLiveSession:&session error:outError]) {
      lqRecheckDevices();
      return NO;
    }
    const uint64_t gen = ++_nextGen;
    os_log(gLog, "startStream sensor=%u gen=%llu", _sensor, (unsigned long long)gen);
    atomic_store(&_activeGen, gen);
    dispatch_group_async(_captureGroup, _captureQueue, ^{
      [self captureLoopForGeneration:gen initialSession:session];
    });
  }
  return YES;
}

- (BOOL)stopStreamAndReturnError:(NSError **)outError
{
  const int64_t stopWaitNs = 9LL * NSEC_PER_SEC;
  @synchronized(_lifecycleLock) {
    if (atomic_exchange(&_activeGen, 0) != 0) {
      os_log(gLog, "stopStream sensor=%u", _sensor);
    }
    if (dispatch_group_wait(_captureGroup, dispatch_time(DISPATCH_TIME_NOW, stopWaitNs)) != 0) {
      os_log_error(gLog, "stopStream sensor=%u timed out waiting for capture teardown", _sensor);
      if (outError) {
        *outError = [NSError errorWithDomain:NSPOSIXErrorDomain code:ETIMEDOUT userInfo:nil];
      }
      return NO;
    }
  }
  return YES;
}

@end

// ----------------------------------------------------------------------------- Device Source

@interface LiuqinCameraDeviceSource : NSObject <CMIOExtensionDeviceSource>
@property(nonatomic, strong) CMIOExtensionDevice *device;
@property(nonatomic, strong) LiuqinCameraStreamSource *streamSource;
- (instancetype)initWithLocalizedName:(NSString *)name
                             deviceID:(NSUUID *)deviceID
                             streamID:(NSUUID *)streamID
                               sensor:(uint32_t)sensor
                        transportType:(uint32_t)transportType
                    canBeDefaultInput:(BOOL)canBeDefaultInput;
@end

@implementation LiuqinCameraDeviceSource {
  uint32_t _transportType;
  BOOL _canBeDefaultInput;
}

- (instancetype)initWithLocalizedName:(NSString *)name
                             deviceID:(NSUUID *)deviceID
                             streamID:(NSUUID *)streamID
                               sensor:(uint32_t)sensor
                        transportType:(uint32_t)transportType
                    canBeDefaultInput:(BOOL)canBeDefaultInput
{
  self = [super init];
  if (!self) return nil;
  _transportType = transportType;
  _canBeDefaultInput = canBeDefaultInput;
  _device = [CMIOExtensionDevice deviceWithLocalizedName:name
                                                deviceID:deviceID
                                          legacyDeviceID:deviceID.UUIDString
                                                  source:self];
  _streamSource = [[LiuqinCameraStreamSource alloc] initWithLocalizedName:name
                                                                streamID:streamID
                                                                  sensor:sensor];
  if (!_streamSource) return nil;
  NSError *err = nil;
  if (![_device addStream:_streamSource.stream error:&err]) {
    os_log_error(gLog, "addStream failed: %{public}@", err);
    return nil;
  }
  return self;
}

- (NSSet<CMIOExtensionProperty> *)availableProperties
{
  return [NSSet setWithObjects:
      CMIOExtensionPropertyDeviceModel,
      CMIOExtensionPropertyDeviceTransportType,
      CMIOExtensionPropertyDeviceIsSuspended,
      CMIOExtensionPropertyDeviceCanBeDefaultInputDevice,
      nil];
}

- (CMIOExtensionDeviceProperties *)devicePropertiesForProperties:(NSSet<CMIOExtensionProperty> *)properties
                                                           error:(NSError **)outError
{
  (void)outError;
  CMIOExtensionDeviceProperties *p = [CMIOExtensionDeviceProperties devicePropertiesWithDictionary:@{}];
  if ([properties containsObject:CMIOExtensionPropertyDeviceModel]) p.model = @"Xiaomi Pad 6 Pro";
  if ([properties containsObject:CMIOExtensionPropertyDeviceTransportType])
    p.transportType = @(_transportType);
  if ([properties containsObject:CMIOExtensionPropertyDeviceIsSuspended]) p.suspended = @NO;
  if ([properties containsObject:CMIOExtensionPropertyDeviceCanBeDefaultInputDevice]) {
    [p setPropertyState:[CMIOExtensionPropertyState
                            propertyStateWithValue:@(_canBeDefaultInput)
                                        attributes:CMIOExtensionPropertyAttributes.readOnlyPropertyAttribute]
            forProperty:CMIOExtensionPropertyDeviceCanBeDefaultInputDevice];
  }
  return p;
}

- (BOOL)setDeviceProperties:(CMIOExtensionDeviceProperties *)deviceProperties error:(NSError **)outError
{
  (void)deviceProperties;
  (void)outError;
  return YES;
}

@end

// ----------------------------------------------------------------------------- Provider Source

typedef struct {
  NSString *__unsafe_unretained name;
  NSString *__unsafe_unretained deviceUUID;
  NSString *__unsafe_unretained streamUUID;
  uint32_t sensor;
  uint32_t transportType;
  BOOL canBeDefaultInput;
} LiuqinDeviceSpec;
static const LiuqinDeviceSpec kDevices[] = {
    {@"小米平板前置摄像头", @"A8475600-6D43-4B2A-8201-000000000001", @"A8475600-6D43-4B2A-8202-000000000001",
     LQFront, kLiuqinTransportBuiltIn, YES},
    {@"小米平板后置摄像头", @"A8475600-6D43-4B2A-8201-000000000002", @"A8475600-6D43-4B2A-8202-000000000002",
     LQRear, kLiuqinTransportBuiltIn, NO},
};

@interface LiuqinCameraProviderSource : NSObject <CMIOExtensionProviderSource>
@property(nonatomic, strong) CMIOExtensionProvider *provider;
- (instancetype)initWithClientQueue:(dispatch_queue_t)clientQueue;
- (void)inventoryChanged;
@end

static void lqDrainMatches(io_iterator_t it) {
  io_object_t service;
  while ((service=IOIteratorNext(it))!=IO_OBJECT_NULL) IOObjectRelease(service);
}

static void lqCameraNotice(void *ref, io_iterator_t it) {
  @autoreleasepool {
    lqDrainMatches(it);
    [(__bridge LiuqinCameraProviderSource *)ref inventoryChanged];
  }
}

@implementation LiuqinCameraProviderSource {
  IONotificationPortRef _notifications;
  io_iterator_t _matches, _terminations;
  LiuqinCameraDeviceSource *_devices[2];
  uint64_t _inventoryEpoch;
}

- (instancetype)initWithClientQueue:(dispatch_queue_t)clientQueue
{
  self = [super init];
  if (!self) return nil;
  _provider = [CMIOExtensionProvider providerWithSource:self clientQueue:clientQueue];
  if (!_provider) return nil;
  _notifications=IONotificationPortCreate(kIOMainPortDefault);
  if (!_notifications) return nil;
  // Arm both iterators before reading the initial hardware mask. A service
  // can appear while the system extension is starting, or after resume.
  if (IOServiceAddMatchingNotification(_notifications,kIOTerminatedNotification,
        IOServiceMatching(LIUQIN_CAMERA_SERVICE),lqCameraNotice,(__bridge void *)self,
        &_terminations)!=KERN_SUCCESS) return nil;
  lqDrainMatches(_terminations);
  if (IOServiceAddMatchingNotification(_notifications,kIOFirstMatchNotification,
        IOServiceMatching(LIUQIN_CAMERA_SERVICE),lqCameraNotice,(__bridge void *)self,
        &_matches)!=KERN_SUCCESS) return nil;
  lqDrainMatches(_matches);
  IONotificationPortSetDispatchQueue(_notifications,dispatch_get_main_queue());
  [self inventoryChanged];
  return self;
}

- (void)dealloc
{
  if (_notifications) IONotificationPortSetDispatchQueue(_notifications,NULL);
  if (_matches) IOObjectRelease(_matches);
  if (_terminations) IOObjectRelease(_terminations);
  if (_notifications) IONotificationPortDestroy(_notifications);
}

- (void)refreshEpoch:(uint64_t)epoch attempt:(unsigned)attempt
{
  if (epoch!=_inventoryEpoch) return;
  const uint32_t available = lqAvailable();
  const NSUInteger deviceCount = sizeof(kDevices) / sizeof(kDevices[0]);
  BOOL retry=NO;
  for (NSUInteger i = 0; i < deviceCount; ++i) {
    const LiuqinDeviceSpec *spec = &kDevices[i];
    NSError *err = nil;
    if (!(available & (1u << spec->sensor))) {
      if (_devices[i]) {
        if (![_devices[i].streamSource stopStreamAndReturnError:&err] ||
            ![_provider removeDevice:_devices[i].device error:&err]) {
          os_log_error(gLog,"removeDevice failed: %{public}@",err);
          retry=YES;
        } else _devices[i]=nil;
      }
      continue;
    }
    if (_devices[i]) continue;
    NSUUID *devId = [[NSUUID alloc] initWithUUIDString:spec->deviceUUID];
    NSUUID *strId = [[NSUUID alloc] initWithUUIDString:spec->streamUUID];
    LiuqinCameraDeviceSource *dev = [[LiuqinCameraDeviceSource alloc] initWithLocalizedName:spec->name
                                                                                 deviceID:devId
                                                                                 streamID:strId
                                                                                   sensor:spec->sensor
                                                                            transportType:spec->transportType
                                                                        canBeDefaultInput:spec->canBeDefaultInput];
    if (!dev) { retry=YES; continue; }
    if (![_provider addDevice:dev.device error:&err]) {
      os_log_error(gLog, "addDevice(%{public}@) failed: %{public}@", spec->name, err);
      retry=YES;
      continue;
    }
    _devices[i]=dev;
  }
  // Some providers publish before they accept opens. Do not poll forever
  // or publish placeholder cameras when neither module has been detected.
  if ((!available||retry)&&attempt<4) {
    __weak LiuqinCameraProviderSource *weakSelf=self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(250LL<<attempt)*NSEC_PER_MSEC),
                   dispatch_get_main_queue(),^{
      [weakSelf refreshEpoch:epoch attempt:attempt+1];
    });
  }
}

- (void)inventoryChanged
{
  [self refreshEpoch:++_inventoryEpoch attempt:0];
}

- (BOOL)connectClient:(CMIOExtensionClient *)client error:(NSError **)outError
{
  (void)outError;
  (void)client;
  return YES;
}

- (void)disconnectClient:(CMIOExtensionClient *)client
{
  (void)client;
}

- (NSSet<CMIOExtensionProperty> *)availableProperties
{
  return [NSSet setWithObjects:
      CMIOExtensionPropertyProviderName,
      CMIOExtensionPropertyProviderManufacturer,
      nil];
}

- (CMIOExtensionProviderProperties *)providerPropertiesForProperties:(NSSet<CMIOExtensionProperty> *)properties
                                                               error:(NSError **)outError
{
  (void)outError;
  CMIOExtensionProviderProperties *p = [CMIOExtensionProviderProperties providerPropertiesWithDictionary:@{}];
  if ([properties containsObject:CMIOExtensionPropertyProviderName]) p.name = @"Liuqin Camera";
  if ([properties containsObject:CMIOExtensionPropertyProviderManufacturer]) p.manufacturer = @"Liuqin";
  return p;
}

- (BOOL)setProviderProperties:(CMIOExtensionProviderProperties *)providerProperties error:(NSError **)outError
{
  (void)providerProperties;
  (void)outError;
  return YES;
}

@end

static LiuqinCameraProviderSource *gProviderSource;
static void lqRecheckDevices(void)
{
  dispatch_async(dispatch_get_main_queue(), ^{
    [gProviderSource inventoryChanged];
  });
}

int main(void)
{
  @autoreleasepool {
    gLog = os_log_create("org.liuqin.camera.extension", "provider");
    os_log(gLog, "LiuqinCameraExtension starting");
    // CMIOExtensionProvider.source is weak; retain in a static global so -O3 ARC cannot release it before CFRunLoopRun().
    gProviderSource = [[LiuqinCameraProviderSource alloc] initWithClientQueue:nil];
    if (!gProviderSource) {
      os_log_error(gLog, "failed to initialize LiuqinCameraProviderSource");
      return 1;
    }
    [CMIOExtensionProvider startServiceWithProvider:gProviderSource.provider];
    CFRunLoopRun();
  }
  return 0;
}
