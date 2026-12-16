// license:BSD-3-Clause

// VPMU app: looking at many places at once. A place may not answer for a long time (a folder on a server that is
// gone, a drive that fails, a link to either), and the system gives no way to ask it only so long: each is looked at
// on a thread of its own, so that it holds up neither the others nor the caller, who goes on without it.
#pragma once

#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <vector>

// A look at one place. It owns all it uses (by value): one that gets no answer outlives the call, and ends alone.
// It calls `answered` once the place has answered: what it still reads may then take its time
template <class T>
using Look = std::function<T(const std::function<void()>& answered)>;

// What each look found, in their order; none for a place that has not answered after `answer`, or is not read through
// after `all`
template <class T>
std::vector<std::optional<T>> look_at_all(const std::vector<Look<T>>& looks, std::chrono::milliseconds answer, std::chrono::milliseconds all)
{
   struct State
   {
      std::mutex m;
      std::condition_variable changed;
      std::vector<std::optional<T>> found;
      std::vector<char> answered, ended;
   };
   const auto s = std::make_shared<State>();
   s->found.resize(looks.size());
   s->answered.assign(looks.size(), 0);
   s->ended.assign(looks.size(), 0);
   const auto start = std::chrono::steady_clock::now();
   for (size_t i = 0; i < looks.size(); i++)
   {
      try
      {
         std::thread([s, i, look = looks[i]] {
            std::optional<T> found;
            try
            {
               found = look([s, i] {
                  std::lock_guard<std::mutex> lock(s->m);
                  s->answered[i] = 1;
               });
            }
            catch (const std::exception&)
            {
            }
            std::lock_guard<std::mutex> lock(s->m);
            s->found[i] = std::move(found);
            s->ended[i] = 1;
            s->changed.notify_all();
         }).detach();
      }
      catch (const std::system_error&)   // no thread to be had
      {
         std::lock_guard<std::mutex> lock(s->m);
         s->ended[i] = 1;
      }
   }
   // `waiting`: places still looked at; only_answered: of those that have answered
   const auto waiting = [&s](bool only_answered) {
      for (size_t i = 0; i < s->ended.size(); i++)
         if (!s->ended[i] && (!only_answered || s->answered[i]))
            return true;
      return false;
   };
   std::unique_lock<std::mutex> lock(s->m);
   s->changed.wait_until(lock, start + answer, [&] { return !waiting(false); });
   s->changed.wait_until(lock, start + all, [&] { return !waiting(true); });
   return s->found;   // a copy: the looks still running keep theirs
}
