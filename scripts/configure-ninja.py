#!/usr/bin/env python
# encoding: utf-8
# Copyright (C) 2025 Velaron
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.

from __future__ import print_function

import argparse
import os
import subprocess
import sys
import io


def check_repo(name, branch, url, path):
	if not os.path.exists(path):
		print("{} not found. Cloning...".format(name))
		git_exec = ["git", "clone", "--branch", branch, url, path]
		git_process = subprocess.Popen(git_exec)
		git_process.wait()
		if git_process.returncode != 0:
			print("{} clone failed with exit code {}".format(name, git_process.returncode), file=sys.stderr)
			return False
	return True


def run_cmake(root, out, toolchain, abi, build_type, ndk_root, min_sdk, *args):
	cmake_exec = ["cmake", "-H{}".format(root),
		"-DCMAKE_BUILD_TYPE={}".format(build_type),
		"-DCMAKE_TOOLCHAIN_FILE={}".format(toolchain),
		"-DANDROID_ABI={}".format(abi),
		"-DANDROID_NDK={}".format(ndk_root),
		"-DANDROID_PLATFORM=android-{}".format(min_sdk),
		"-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
		"-DCMAKE_SYSTEM_NAME=Android",
		"-DCMAKE_SYSTEM_VERSION={}".format(min_sdk),
		"-B{}".format(out), "-GNinja"]

	cmake_exec.extend(args)
	cmake_process = subprocess.Popen(cmake_exec)
	cmake_process.wait()
	if cmake_process.returncode != 0:
		print("CMake configuration failed for {} with exit code {}".format(root, cmake_process.returncode), file=sys.stderr)
		return False
	return True


def main():
	parser = argparse.ArgumentParser()
	parser.add_argument("wscript_path")
	parser.add_argument("--variant")
	parser.add_argument("--abi")
	parser.add_argument("--configuration-dir")
	parser.add_argument("--ndk-version")
	parser.add_argument("--min-sdk-version")
	parser.add_argument("--ndk-root")

	args, unknown = parser.parse_known_args()

	abi = args.abi

	cmake_build_type = "Debug" if args.variant in ["debug", "asan"] else "Release"
	cmake_toolchain_path = os.path.join(args.ndk_root, "build", "cmake", "android.toolchain.cmake")

	# configure SDL2
	sdl_path = os.path.join(args.wscript_path, "3rdparty", "SDL")
	if not check_repo("SDL", "release-2.32.8", "https://github.com/libsdl-org/SDL", sdl_path):
		return 1

	sdl_out_path = os.path.join(args.configuration_dir, "SDL")

	if not run_cmake(sdl_path, sdl_out_path, cmake_toolchain_path, abi, cmake_build_type, args.ndk_root, args.min_sdk_version,
			  "-DSDL_RENDER=OFF", "-DSDL_POWER=OFF", "-DSDL_VULKAN=OFF", "-DSDL_DISKAUDIO=OFF",
			  "-DSDL_DUMMYAUDIO=OFF", "-DSDL_DUMMYVIDEO=OFF",
			  "-DSDL_VULKAN=OFF", "-DSDL_OFFSCREEN=OFF", "-DSDL_STATIC=OFF"):
		return 1

	# configure hlsdk-portable
	hlsdk_path = os.path.join(args.wscript_path, "3rdparty", "hlsdk-portable")
	if not check_repo("hlsdk-portable", "mobile_hacks", "https://github.com/FWGS/hlsdk-portable", hlsdk_path):
		return 1

	hlsdk_out_path = os.path.join(args.configuration_dir, "hlsdk-portable")

	if not run_cmake(hlsdk_path, hlsdk_out_path, cmake_toolchain_path, abi, cmake_build_type, args.ndk_root,
			  args.min_sdk_version, "-DANDROID_APK=ON"):
		return 1

	# configure mainui_cpp
	mainui_path = os.path.join(args.wscript_path, "3rdparty", "mainui")
	mainui_out_path = os.path.join(args.configuration_dir, "mainui")

	if not run_cmake(mainui_path, mainui_out_path, cmake_toolchain_path, abi, cmake_build_type, args.ndk_root,
		args.min_sdk_version, "-DBUILD_AS_PART_OF_ENGINE=ON"):
		return 1

	# waf configure
	waf_path = os.path.join(args.wscript_path, "waf")
	out_path = os.path.join(args.configuration_dir, "xash3d-fwgs")
	ninja_pointer = os.path.join(args.configuration_dir, "build.ninja.txt")
	ninja_file = os.path.join(out_path, "build.ninja")

	if os.path.isdir(args.configuration_dir):
		if os.path.exists(ninja_pointer):
			os.unlink(ninja_pointer)
	else:
		os.makedirs(args.configuration_dir)

	waf_build_type = "debug" if args.variant in ["debug", "asan"] else "release"

	env = os.environ.copy()
	env["WAFLOCK"] = ".lock-waf_android_{}_build".format(abi)
	env["ANDROID_NDK"] = args.ndk_root
	env["BUILD_CMAKE_LIBRARY_OUTPUT_DIRECTORY"] = sdl_out_path

	waf_exec = [sys.executable, waf_path, "configure", "-t", args.wscript_path, "-o", out_path,
				"-T", waf_build_type, "--android={},,{}".format(abi, args.min_sdk_version), "-s",
				sdl_path, "--skip-sdl2-sanity-check", "--enable-bundled-deps"]

	# optional prebuilt ffmpeg from FWGS/FFmpeg-Builds
	ffmpeg_path = os.path.join(args.wscript_path, "3rdparty", "ffmpeg", abi)
	if os.path.isdir(ffmpeg_path):
		waf_exec += ["--enable-ffmpeg", "--enable-ffmpeg-dlopen", "--ffmpeg-dir={}".format(ffmpeg_path)]

	waf_exec += ["ninja"]

	process = subprocess.Popen(waf_exec, env=env)
	process.wait()
	if process.returncode != 0:
		print("Waf configuration failed with exit code {}".format(process.returncode), file=sys.stderr)
		return process.returncode

	if not os.path.isfile(ninja_file):
		print("Waf configuration completed without generating {}".format(ninja_file), file=sys.stderr)
		return 1

	with io.open(ninja_pointer, "w", encoding="utf-8") as f:
		f.write(ninja_file)

	# required for Android Studio
	return 0


if __name__ == "__main__":
	sys.exit(main())
