
import std.compat;
import skl.halo;
import skl.halo.host;
import mcpplibs.mtest;

using mcpplibs::mtest::expect;
using mcpplibs::mtest::fatal;
using mcpplibs::mtest::tag;
using mcpplibs::mtest::UTest;

UTest case_smoke{"halo.smoke", tag{"[halo]"}, [] {
                     auto created = skl::halo::Runtime::create(skl::halo::Config{});
                     expect(fatal(static_cast<bool>(created)));
                     auto runtime = std::move(created).value();
                     expect(fatal(runtime->start().ok()));
                     expect(fatal(runtime->is_running()));
                     expect(fatal(runtime->shutdown(std::chrono::milliseconds{1'000}).ok()));
                 }};
