// WiVRn on Quest 1 with SteamVR: vrclient reports the Touch controllers' aim/grip
// poses with ORIENTATION_VALID|ORIENTATION_TRACKED but not POSITION_VALID (flags 0x5),
// although it fills the arm-model position. WiVRn's locate_controller() rejects any
// pose without POSITION_VALID, so controller models and pointers disappear.
// This preload adds the position bits when vrclient gave a tracked, plausible pose.
//
// Build (on the headset, as steamos):
// g++ -O2 -shared -fPIC -std=c++17 -o ../lib/libwivrn_posfix.so wivrn_posfix.cpp -ldl
#include <openxr/openxr.h>
#include <dlfcn.h>
#include <cmath>
#include <cstring>

namespace {
constexpr XrSpaceLocationFlags kOrient = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
constexpr XrSpaceLocationFlags kOrientTracked = XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
constexpr XrSpaceLocationFlags kPos = XR_SPACE_LOCATION_POSITION_VALID_BIT;
constexpr XrSpaceLocationFlags kPosTracked = XR_SPACE_LOCATION_POSITION_TRACKED_BIT;

void fix_pose(XrSpaceLocationFlags & flags, const XrPosef & pose)
{
	if ((flags & kOrient) == 0 or (flags & kOrientTracked) == 0 or (flags & kPos) != 0)
		return;
	const auto & p = pose.position;
	const auto & q = pose.orientation;
	if (not std::isfinite(p.x) or not std::isfinite(p.y) or not std::isfinite(p.z))
		return;
	if (not std::isfinite(q.w) or not std::isfinite(q.x) or not std::isfinite(q.y) or not std::isfinite(q.z))
		return;
	const float p2 = p.x * p.x + p.y * p.y + p.z * p.z;
	if (not(p2 > 1e-6f and p2 < 10000.0f))
		return;
	const float q2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
	if (not(q2 > 0.25f and q2 < 4.0f))
		return;
	flags |= kPos | kPosTracked;
}

void fix_location(XrSpaceLocation & loc)
{
	fix_pose(loc.locationFlags, loc.pose);
}

void fix_location(XrSpaceLocationData & loc)
{
	fix_pose(loc.locationFlags, loc.pose);
}

void fix_locations(XrSpaceLocations * locations)
{
	if (locations == nullptr or locations->locations == nullptr)
		return;
	for (uint32_t i = 0; i < locations->locationCount; ++i)
		fix_location(locations->locations[i]);
}

using PFN_gipa = PFN_xrGetInstanceProcAddr;
using PFN_locate_space = PFN_xrLocateSpace;
using PFN_locate_spaces = PFN_xrLocateSpaces;

PFN_gipa real_gipa()
{
	static PFN_gipa f = nullptr;
	if (f == nullptr)
		f = reinterpret_cast<PFN_gipa>(dlsym(RTLD_NEXT, "xrGetInstanceProcAddr"));
	return f;
}

PFN_locate_space real_locate_space()
{
	static PFN_locate_space f = nullptr;
	if (f == nullptr)
		f = reinterpret_cast<PFN_locate_space>(dlsym(RTLD_NEXT, "xrLocateSpace"));
	return f;
}

PFN_locate_spaces next_locate_spaces = nullptr;
PFN_locate_spaces next_locate_spaces_khr = nullptr;

XrResult XRAPI_CALL wrap_locate_space(XrSpace space, XrSpace baseSpace, XrTime time, XrSpaceLocation * location)
{
	auto f = real_locate_space();
	if (f == nullptr)
		return XR_ERROR_FUNCTION_UNSUPPORTED;
	XrResult r = f(space, baseSpace, time, location);
	if (XR_SUCCEEDED(r) and location != nullptr)
		fix_location(*location);
	return r;
}

XrResult run_locate_spaces(PFN_locate_spaces f, XrSession session, const XrSpacesLocateInfo * info, XrSpaceLocations * locations)
{
	if (f == nullptr)
		return XR_ERROR_FUNCTION_UNSUPPORTED;
	XrResult r = f(session, info, locations);
	if (XR_SUCCEEDED(r))
		fix_locations(locations);
	return r;
}

XrResult XRAPI_CALL wrap_locate_spaces(XrSession session, const XrSpacesLocateInfo * info, XrSpaceLocations * locations)
{
	return run_locate_spaces(next_locate_spaces, session, info, locations);
}

XrResult XRAPI_CALL wrap_locate_spaces_khr(XrSession session, const XrSpacesLocateInfo * info, XrSpaceLocations * locations)
{
	return run_locate_spaces(next_locate_spaces_khr, session, info, locations);
}
} // namespace

extern "C" XRAPI_ATTR XrResult XRAPI_CALL xrLocateSpace(XrSpace space, XrSpace baseSpace, XrTime time, XrSpaceLocation * location)
{
	return wrap_locate_space(space, baseSpace, time, location);
}

extern "C" XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(XrInstance instance, const char * name, PFN_xrVoidFunction * function)
{
	auto g = real_gipa();
	if (g == nullptr)
		return XR_ERROR_FUNCTION_UNSUPPORTED;
	XrResult r = g(instance, name, function);
	if (XR_SUCCEEDED(r) and function != nullptr and *function != nullptr and name != nullptr)
	{
		if (std::strcmp(name, "xrLocateSpace") == 0)
			*function = reinterpret_cast<PFN_xrVoidFunction>(wrap_locate_space);
		else if (std::strcmp(name, "xrLocateSpacesKHR") == 0)
		{
			next_locate_spaces_khr = reinterpret_cast<PFN_locate_spaces>(*function);
			*function = reinterpret_cast<PFN_xrVoidFunction>(wrap_locate_spaces_khr);
		}
		else if (std::strcmp(name, "xrLocateSpaces") == 0)
		{
			next_locate_spaces = reinterpret_cast<PFN_locate_spaces>(*function);
			*function = reinterpret_cast<PFN_xrVoidFunction>(wrap_locate_spaces);
		}
	}
	return r;
}
