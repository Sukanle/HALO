// Compile boundary test: this consumer imports only `skl.halo`, never Quill
// or the host-only module. It verifies that the public module interface is
// self-contained and does not leak Quill types.

import std.compat;
import skl.halo;
import mcpplibs.mtest;

using mcpplibs::mtest::expect;
using mcpplibs::mtest::fatal;
using mcpplibs::mtest::tag;
using mcpplibs::mtest::UTest;

UTest case_public_boundary{"halo.public.boundary", tag{"[halo]"}, [] {
                               static_assert(static_cast<std::uint8_t>(skl::halo::Level::trace) == 0);
                               static_assert(static_cast<std::uint8_t>(skl::halo::Level::critical) == 5);
                               static_assert(static_cast<std::uint8_t>(skl::halo::Level::off) == 6);
                               expect(fatal(skl::halo::HaloError_domain.descriptor.domain != 0));
                               expect(fatal(skl::halo::HALO_MODULE_ID == 0X004));

                               skl::halo::Config config;
                               config.emergency_enabled = false;
                               auto created = skl::halo::Runtime::create(std::move(config));
                               expect(fatal(static_cast<bool>(created)));
                               auto runtime = std::move(created).value();
                               expect(fatal(runtime->start().ok()));
                               expect(fatal(runtime->shutdown(std::chrono::milliseconds{1'000}).ok()));
                           }};
