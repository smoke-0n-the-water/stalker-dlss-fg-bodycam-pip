////////////////////////////////////////////////////////////////////////////
//	Module 		: alife_save_object_guard.h
//	Description : Checks on one saved A-Life object record, before any of it is parsed.
//
//	A record in OBJECT_CHUNK_DATA is two frames: u16 size + spawn packet, then
//	u16 size + update packet. When both frames fit the stream, the next record
//	starts right after them whatever is inside, so a bad record can be dropped
//	and loading goes on. A frame that does not fit means the stream is out of
//	step: the save is damaged as a whole and loading must stop.
//
//	No engine headers here on purpose: tools/save_compat_tests builds this file
//	on its own and feeds it hand-made records.
////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

namespace alife_save_guard
{
// Same values as M_UPDATE / M_SPAWN in xrMessages.h.
constexpr std::uint16_t packet_update = 0;
constexpr std::uint16_t packet_spawn = 1;
constexpr std::uint16_t invalid_id = 0xffff;
// CSE_Abstract::Spawn_Read copies name_replace into a string256.
constexpr std::size_t name_replace_limit = 256;

enum class frame_status
{
	ok,
	truncated, // not even the u16 size is left
	bad_size, // size < 2, over the packet limit, or past the end of the stream
};

struct record_frames
{
	const std::uint8_t* spawn = nullptr;
	std::uint16_t spawn_size = 0;
	const std::uint8_t* update = nullptr;
	std::uint16_t update_size = 0;
	std::size_t consumed = 0; // bytes of the stream both frames take, sizes included
};

inline std::uint16_t read_u16(const std::uint8_t* p)
{
	std::uint16_t value;
	std::memcpy(&value, p, sizeof(value));
	return value;
}

inline frame_status read_frame(const std::uint8_t* data, std::size_t available, std::uint32_t packet_limit,
                               const std::uint8_t*& body, std::uint16_t& size, std::size_t& consumed)
{
	if (available < sizeof(std::uint16_t))
		return frame_status::truncated;
	size = read_u16(data);
	if (size < sizeof(std::uint16_t) || size > packet_limit || size > available - sizeof(std::uint16_t))
		return frame_status::bad_size;
	body = data + sizeof(std::uint16_t);
	consumed = sizeof(std::uint16_t) + size;
	return frame_status::ok;
}

// Frames of the record at data. On anything but ok the stream position is unknown.
inline frame_status read_record(const std::uint8_t* data, std::size_t available, std::uint32_t packet_limit,
                                record_frames& out)
{
	std::size_t spawn_consumed = 0, update_consumed = 0;
	frame_status status = read_frame(data, available, packet_limit, out.spawn, out.spawn_size, spawn_consumed);
	if (status != frame_status::ok)
		return status;
	status = read_frame(data + spawn_consumed, available - spawn_consumed, packet_limit, out.update,
	                    out.update_size, update_consumed);
	if (status != frame_status::ok)
		return status;
	out.consumed = spawn_consumed + update_consumed;
	return frame_status::ok;
}

enum class record_status
{
	ok,
	bad_spawn_id, // spawn frame does not start with M_SPAWN
	bad_update_id, // update frame does not start with M_UPDATE
	bad_section, // section name empty, unterminated or too long
	bad_name, // name_replace unterminated or too long for Spawn_Read
};

inline const char* describe(record_status status)
{
	switch (status)
	{
	case record_status::ok: return "ok";
	case record_status::bad_spawn_id: return "spawn packet does not start with M_SPAWN";
	case record_status::bad_update_id: return "update packet does not start with M_UPDATE";
	case record_status::bad_section: return "section name empty, unterminated or too long";
	case record_status::bad_name: return "object name unterminated or too long";
	}
	return "unknown";
}

// What the log needs to name a record that will not be loaded. Read straight
// from the spawn frame, so it is known even when the entity cannot be created.
struct record_info
{
	char section[64] = {};
	char name[64] = {}; // name_replace, cut to fit
	std::uint16_t id = invalid_id;
	std::uint16_t parent = invalid_id;
	bool ids_known = false;
};

// Checks the parts of the record the engine reads with no bounds of its own
// (packet ids, section name, name_replace) and fills info.
inline record_status check_record(const record_frames& frames, record_info& info)
{
	info = record_info();
	if (read_u16(frames.spawn) != packet_spawn)
		return record_status::bad_spawn_id;
	if (read_u16(frames.update) != packet_update)
		return record_status::bad_update_id;

	const std::uint8_t* p = frames.spawn + sizeof(std::uint16_t);
	std::size_t left = frames.spawn_size - sizeof(std::uint16_t);

	const void* end = std::memchr(p, 0, left);
	if (!end)
		return record_status::bad_section;
	std::size_t length = static_cast<const std::uint8_t*>(end) - p;
	if (!length || length >= sizeof(info.section))
		return record_status::bad_section;
	std::memcpy(info.section, p, length + 1);
	p += length + 1;
	left -= length + 1;

	end = std::memchr(p, 0, left);
	if (!end)
		return record_status::bad_name;
	length = static_cast<const std::uint8_t*>(end) - p;
	if (length >= name_replace_limit)
		return record_status::bad_name;
	const std::size_t shown = length < sizeof(info.name) - 1 ? length : sizeof(info.name) - 1;
	std::memcpy(info.name, p, shown);
	info.name[shown] = 0;
	p += length + 1;
	left -= length + 1;

	// CSE_Abstract::Spawn_Read: u8 game id, u8 RP, position, angle, u16 respawn time, then ID and ID_Parent.
	constexpr std::size_t ids_offset = 2 * sizeof(std::uint8_t) + 6 * sizeof(float) + sizeof(std::uint16_t);
	if (left >= ids_offset + 2 * sizeof(std::uint16_t))
	{
		info.id = read_u16(p + ids_offset);
		info.parent = read_u16(p + ids_offset + sizeof(std::uint16_t));
		info.ids_known = true;
	}
	return record_status::ok;
}

// A damaged frame size that still fits the stream puts the reader out of step, and
// from there almost every record fails check_record. One or two bad records is
// damage to those objects; this many means the rest of the data cannot be trusted.
// Objects of removed mods do not count: dropping a large mod skips thousands.
constexpr std::uint32_t max_damaged_records = 16;

// A saved object count that the stream cannot possibly hold (each record is at
// least two sizes and two packet ids).
inline bool plausible_count(std::uint32_t count, std::size_t available)
{
	constexpr std::size_t minimum_record = 4 * sizeof(std::uint16_t);
	return count <= available / minimum_record;
}

enum class orphan_reason
{
	parent_missing,
	parent_is_self,
	parent_dropped, // its parent is itself being dropped
};

inline const char* describe(orphan_reason reason)
{
	switch (reason)
	{
	case orphan_reason::parent_missing: return "its parent is not in the save";
	case orphan_reason::parent_is_self: return "it names itself as parent";
	case orphan_reason::parent_dropped: return "its parent is dropped";
	}
	return "unknown";
}

// Objects that register_object() would attach to a parent that is not there
// (a dereference of a null parent in release builds), and everything under them.
// parents: object id -> ID_Parent, invalid_id when it has none.
inline std::map<std::uint16_t, orphan_reason> find_orphans(const std::map<std::uint16_t, std::uint16_t>& parents)
{
	std::map<std::uint16_t, orphan_reason> dropped;
	for (const auto& entry : parents)
	{
		if (entry.second == invalid_id)
			continue;
		if (entry.second == entry.first)
			dropped.emplace(entry.first, orphan_reason::parent_is_self);
		else if (parents.find(entry.second) == parents.end())
			dropped.emplace(entry.first, orphan_reason::parent_missing);
	}

	// Children of dropped objects, to any depth.
	for (bool grew = !dropped.empty(); grew;)
	{
		grew = false;
		for (const auto& entry : parents)
		{
			if (entry.second == invalid_id || dropped.count(entry.first))
				continue;
			if (dropped.count(entry.second))
			{
				dropped.emplace(entry.first, orphan_reason::parent_dropped);
				grew = true;
			}
		}
	}
	return dropped;
}

// Squad member ids the loaded save can still register: present and a monster.
// Returns the ids to leave out, in input order.
template <typename IsMonster>
std::vector<std::uint16_t> unusable_members(const std::vector<std::uint16_t>& members, IsMonster is_monster)
{
	std::vector<std::uint16_t> result;
	for (const std::uint16_t id : members)
		if (!is_monster(id))
			result.push_back(id);
	return result;
}
} // namespace alife_save_guard
