// license:BSD-3-Clause

// VPMU app: macOS's own parts (the rest is platform_posix.cpp)
#include "platform.h"

#import <Foundation/Foundation.h>

namespace plat
{

bool http_available() { return true; }

// NSURLSession, ephemeral: no cookies, no cache, nothing kept; only the User-Agent and Accept headers go with it
bool http_get(const std::string& url, const std::string& user_agent, std::string& body, int& status, std::string& error)
{
   status = 0;
   body.clear();
   @autoreleasepool
   {
      NSURL* u = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]];
      if (!u)
      {
         error = "not a URL";
         return false;
      }
      NSURLSessionConfiguration* config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
      config.HTTPCookieStorage = nil;
      config.URLCache = nil;
      config.timeoutIntervalForRequest = 20;
      NSURLSession* session = [NSURLSession sessionWithConfiguration:config];
      NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:u];
      [request setValue:[NSString stringWithUTF8String:user_agent.c_str()] forHTTPHeaderField:@"User-Agent"];
      [request setValue:@"application/vnd.github+json" forHTTPHeaderField:@"Accept"];
      request.HTTPShouldHandleCookies = NO;
      dispatch_semaphore_t done = dispatch_semaphore_create(0);
      __block NSData* got = nil;
      __block NSInteger code = 0;
      __block NSString* why = nil;
      NSURLSessionDataTask* task = [session dataTaskWithRequest:request
                                              completionHandler:^(NSData* data, NSURLResponse* response, NSError* err) {
                                                 got = data;
                                                 if ([response isKindOfClass:[NSHTTPURLResponse class]])
                                                    code = ((NSHTTPURLResponse*)response).statusCode;
                                                 if (err)
                                                    why = err.localizedDescription;
                                                 dispatch_semaphore_signal(done);
                                              }];
      [task resume];
      dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
      [session finishTasksAndInvalidate];
      status = static_cast<int>(code);
      if (why)
      {
         error = why.UTF8String;
         return false;
      }
      if (got)
         body.assign(static_cast<const char*>(got.bytes), got.length);
      return true;
   }
}

} // namespace plat
