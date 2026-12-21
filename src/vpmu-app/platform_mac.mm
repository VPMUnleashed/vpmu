// license:BSD-3-Clause

// VPMU app: macOS's own parts (the rest is platform_posix.cpp)
#include "platform.h"

#import <Foundation/Foundation.h>

namespace plat
{

bool http_available() { return true; }

// NSURLSession, ephemeral: no cookies, no cache, nothing kept; only the User-Agent and Accept headers go with it.
// macOS's App Transport Security keeps it, and the redirects it follows, on HTTPS; the body is handed on once it is in
bool http_fetch(const std::string& url, const std::string& user_agent, const std::string& accept,
   const std::function<bool(const char*, size_t)>& sink, int& status, std::string& error, Transfer* transfer, int timeout,
   const std::string& range)
{
   status = 0;
   if (url.rfind("https://", 0) != 0)
   {
      error = "not an HTTPS address: " + url;
      return false;
   }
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
      config.timeoutIntervalForRequest = 30;
      if (timeout > 0)
         config.timeoutIntervalForResource = timeout;
      NSURLSession* session = [NSURLSession sessionWithConfiguration:config];
      NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:u];
      [request setValue:[NSString stringWithUTF8String:user_agent.c_str()] forHTTPHeaderField:@"User-Agent"];
      [request setValue:[NSString stringWithUTF8String:accept.c_str()] forHTTPHeaderField:@"Accept"];
      if (!range.empty())
         [request setValue:[NSString stringWithUTF8String:("bytes=" + range).c_str()] forHTTPHeaderField:@"Range"];
      request.HTTPShouldHandleCookies = NO;
      dispatch_semaphore_t done = dispatch_semaphore_create(0);
      __block NSData* got = nil;
      __block NSInteger code = 0;
      __block NSString* why = nil;
      __block bool secure = false;
      NSURLSessionDataTask* task = [session dataTaskWithRequest:request
                                              completionHandler:^(NSData* data, NSURLResponse* response, NSError* err) {
                                                 got = data;
                                                 if ([response isKindOfClass:[NSHTTPURLResponse class]])
                                                    code = ((NSHTTPURLResponse*)response).statusCode;
                                                 secure = response.URL && [response.URL.scheme isEqualToString:@"https"];
                                                 if (err)
                                                    why = err.localizedDescription;
                                                 dispatch_semaphore_signal(done);
                                              }];
      [task resume];
      // its progress while it runs, and its stop
      while (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC)) != 0)
      {
         if (!transfer)
            continue;
         if (task.countOfBytesExpectedToReceive > 0)
            transfer->total = static_cast<uint64_t>(task.countOfBytesExpectedToReceive);
         transfer->got = static_cast<uint64_t>(task.countOfBytesReceived);
         if (transfer->cancel)
            [task cancel];
      }
      [session finishTasksAndInvalidate];
      status = static_cast<int>(code);
      if (transfer && transfer->cancel)
      {
         error = "stopped";
         return false;
      }
      if (why)
      {
         error = why.UTF8String;
         return false;
      }
      if (!secure)
      {
         error = "the answer did not come over HTTPS";
         return false;
      }
      if (transfer && got)
         transfer->got = got.length;
      if (got && got.length && !sink(static_cast<const char*>(got.bytes), got.length))
      {
         error = "stopped";
         return false;
      }
      return true;
   }
}

} // namespace plat
