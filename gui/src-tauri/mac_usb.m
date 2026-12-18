#import <Foundation/Foundation.h>
#import <IOUSBHost/IOUSBHost.h>
#import <IOKit/IOKitLib.h>
#include <unistd.h>
#include <sys/mount.h>

static id property(io_service_t node, CFStringRef key) {
    return CFBridgingRelease(IORegistryEntryCreateCFProperty(node, key, NULL, 0));
}

// Only the connected ILCE-6700 in MSC mode, never a service device or card reader.
int main(int argc, const char **argv) {
    @autoreleasepool {
        BOOL probe = argc == 2 && !strcmp(argv[1], "--probe");
        if (!probe && (argc != 2 || geteuid() != 0)) return 1;
        io_iterator_t devices;
        if (IOServiceGetMatchingServices(MACH_PORT_NULL,
                IOServiceMatching("IOUSBHostDevice"), &devices)) return 2;
        io_service_t camera = 0, node;
        unsigned services = 0;
        BOOL otherSony = NO;
        while ((node = IOIteratorNext(devices))) {
            if ([property(node, CFSTR("idVendor")) isEqual:@0x054c]) {
                NSNumber *pid = property(node, CFSTR("idProduct"));
                if ([pid isEqual:@0x0e76] &&
                    [property(node, CFSTR("USB Product Name")) isEqual:@"ILCE-6700"]) {
                    if (camera) { fprintf(stderr, "请只连接一台 α6700。\n"); return 3; }
                    camera = node;
                    continue;
                }
                if ([pid isEqual:@0x0336]) services++;
                else otherSony = YES;
            }
            IOObjectRelease(node);
        }
        if (!IOIteratorIsValid(devices)) return 9;
        IOObjectRelease(devices);
        if (services > 1 || (services && camera)) {
            fprintf(stderr, "检测到多个相机接口，请只连接一台相机。\n");
            return 3;
        }
        if (!camera) {
            if (!probe) return 4;
            puts(services ? "service" : otherSony ? "other" : "absent");
            return 0;
        }
        uint64_t registryID;
        if (IORegistryEntryGetRegistryEntryID(camera, &registryID)) return 5;
        NSString *identity = @(registryID).stringValue;
        if (!probe && ![identity isEqual:@(argv[1])]) return 6;

        io_iterator_t children;
        if (IORegistryEntryCreateIterator(camera, kIOServicePlane,
                kIORegistryIterateRecursively, &children)) return 7;
        NSMutableSet *disks = [NSMutableSet set];
        BOOL storage = NO;
        while ((node = IOIteratorNext(children))) {
            if (IOObjectConformsTo(node, "IOUSBMassStorageDriver")) storage = YES;
            if (IOObjectConformsTo(node, "IOMedia")) {
                NSString *name = property(node, CFSTR("BSD Name"));
                if (![name isKindOfClass:NSString.class] || !name.length) return 8;
                [disks addObject:[@"/dev/" stringByAppendingString:name]];
            }
            IOObjectRelease(node);
        }
        if (!IOIteratorIsValid(children)) return 9;
        IOObjectRelease(children);
        if (!storage) {
            if (probe) puts("msc");
            return 0;
        }
        if (probe) { puts(identity.UTF8String); return 0; }
        // Never force an unmount or eject the camera.
        struct statfs *mounts = NULL;
        int count = getmntinfo(&mounts, MNT_NOWAIT);
        if (count <= 0 || !disks.count) return 10;
        NSMutableSet *mounted = [NSMutableSet set];
        for (int i = 0; i < count; i++) {
            [mounted addObject:@(mounts[i].f_mntfromname)];
        }
        [disks intersectSet:mounted];
        for (NSString *source in disks) {
            NSTask *task = [NSTask new];
            task.executableURL = [NSURL fileURLWithPath:@"/usr/sbin/diskutil"];
            task.arguments = @[@"unmount", source];
            if (![task launchAndReturnError:nil]) return 11;
            [task waitUntilExit];
            if (task.terminationStatus) {
                fprintf(stderr, "无法安全卸载 %s，请先关闭正在使用该卷的程序。\n", source.UTF8String);
                return 12;
            }
        }
        NSError *error = nil;
        IOUSBHostDevice *device = [[IOUSBHostDevice alloc] initWithIOService:camera
            options:IOUSBHostObjectInitOptionsDeviceCapture
            queue:dispatch_queue_create("pilot.usb", NULL) error:&error interestHandler:nil];
        IOObjectRelease(camera);
        if (!device) { fprintf(stderr, "%s\n", error.description.UTF8String); return 13; }
        sleep(1);
        [device destroyWithOptions:IOUSBHostObjectDestroyOptionsDeviceSurrender];
        return 0;
    }
}
