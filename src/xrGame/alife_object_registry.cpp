////////////////////////////////////////////////////////////////////////////
//	Module 		: alife_object_registry.cpp
//	Created 	: 15.01.2003
//  Modified 	: 12.05.2004
//	Author		: Dmitriy Iassenev
//	Description : ALife object registry
////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "alife_object_registry.h"
#include "ai_debug.h"
#include "alife_save_object_guard.h"
#include "object_factory.h"

CALifeObjectRegistry::CALifeObjectRegistry(LPCSTR section)
{
}

CALifeObjectRegistry::~CALifeObjectRegistry()
{
	OBJECT_REGISTRY::iterator const B = m_objects.begin();
	OBJECT_REGISTRY::iterator I = B;
	OBJECT_REGISTRY::iterator const E = m_objects.end();
	for (; I != E; ++I)
		(*I).second->on_unregister();

	for (I = B; I != E; ++I)
		xr_delete((*I).second);
}

void CALifeObjectRegistry::save(IWriter& memory_stream, CSE_ALifeDynamicObject* object, u32& object_count)
{
	++object_count;

	NET_Packet tNetPacket;
	// Spawn
	object->Spawn_Write(tNetPacket,TRUE);
	memory_stream.w_u16(u16(tNetPacket.B.count));
	memory_stream.w(tNetPacket.B.data, tNetPacket.B.count);

	// Update
	tNetPacket.w_begin(M_UPDATE);
	object->UPDATE_Write(tNetPacket);

	memory_stream.w_u16(u16(tNetPacket.B.count));
	memory_stream.w(tNetPacket.B.data, tNetPacket.B.count);

	ALife::OBJECT_VECTOR::const_iterator I = object->children.begin();
	ALife::OBJECT_VECTOR::const_iterator E = object->children.end();
	for (; I != E; ++I)
	{
		CSE_ALifeDynamicObject* child = this->object(*I, true);
		if (!child)
			continue;

		if (!child->can_save())
			continue;

		save(memory_stream, child, object_count);
	}
}

void CALifeObjectRegistry::save(IWriter& memory_stream)
{
	Msg("* Saving objects...");
	memory_stream.open_chunk(OBJECT_CHUNK_DATA);

	u32 position = memory_stream.tell();
	memory_stream.w_u32(u32(-1));

	u32 object_count = 0;
	OBJECT_REGISTRY::iterator I = m_objects.begin();
	OBJECT_REGISTRY::iterator E = m_objects.end();
	for (; I != E; ++I)
	{
		if (!(*I).second->can_save())
			continue;

		if ((*I).second->redundant())
			continue;

		if ((*I).second->ID_Parent != 0xffff)
			continue;

		save(memory_stream, (*I).second, object_count);
	}

	u32 last_position = memory_stream.tell();
	memory_stream.seek(position);
	memory_stream.w_u32(object_count);
	memory_stream.seek(last_position);

	memory_stream.close_chunk();

	Msg("* %d objects are successfully saved", object_count);
}

namespace
{
using namespace alife_save_guard;

// One line per object that is not loaded. Search the log for "! Save load:".
void log_skipped(const record_info& info, LPCSTR reason)
{
	if (info.ids_known)
		Msg("! Save load: skipped object '%s' [%s] id %u parent %u: %s",
			info.name, info.section, u32(info.id), u32(info.parent), reason);
	else
		Msg("! Save load: skipped object '%s' [%s]: %s", info.name, info.section, reason);
}

void log_skipped(const CSE_ALifeDynamicObject* object, LPCSTR reason)
{
	Msg("! Save load: skipped object '%s' [%s] id %u parent %u: %s",
		object->name_replace(), object->s_name.c_str(), u32(object->ID), u32(object->ID_Parent), reason);
}

// Why the entity of this section cannot be created, or nullptr when it can.
// F_entity_Create itself asserts or reads past its class table for the last two.
LPCSTR why_not_creatable(LPCSTR section)
{
	if (!pSettings->section_exist(section))
		return "its section is not in the game configs (removed or changed mod?)";
	if (!pSettings->line_exist(section, "class"))
		return "its section has no 'class' line";
	if (!object_factory().creatable(pSettings->r_clsid(section, "class")))
		return "the engine has no class for it";
	return nullptr;
}
}

// nullptr with *corrupted false: this one record is skipped and logged, the next one
// can be read; *damaged tells a broken record from one the configs cannot create.
// nullptr with *corrupted true: the object data is out of step and the save cannot
// be loaded.
CSE_ALifeDynamicObject* CALifeObjectRegistry::get_object(IReader& file_stream, bool* corrupted, bool* damaged)
{
	if (corrupted)
		*corrupted = false;
	if (damaged)
		*damaged = false;

	const int available = file_stream.elapsed();
	record_frames frames;
	const frame_status framing = read_record(static_cast<const u8*>(file_stream.pointer()),
	                                         available > 0 ? size_t(available) : 0, NET_PacketSizeLimit, frames);
	if (framing != frame_status::ok)
	{
		Msg("! Corrupted saved game: object record at offset %d has %s (%d bytes left)", file_stream.tell(),
			framing == frame_status::truncated ? "no packet size" : "an invalid packet size", available);
		if (corrupted)
			*corrupted = true;
		return nullptr;
	}
	file_stream.advance(int(frames.consumed));

	record_info info;
	const record_status status = check_record(frames, info);
	if (status != record_status::ok)
	{
		log_skipped(info, describe(status));
		if (damaged)
			*damaged = true;
		return nullptr;
	}

#ifdef DEBUG
	if (psAI_Flags.test(aiALife)) {
		Msg					("Loading object %s [%d]b", info.section, frames.spawn_size);
	}
#endif

	if (LPCSTR reason = why_not_creatable(info.section))
	{
		log_skipped(info, reason);
		return nullptr;
	}

	CSE_Abstract* tpSE_Abstract = F_entity_Create(info.section);
	if (!tpSE_Abstract)
	{
		log_skipped(info, "the engine could not create its entity");
		return nullptr;
	}
	CSE_ALifeDynamicObject* tpALifeDynamicObject = smart_cast<CSE_ALifeDynamicObject*>(tpSE_Abstract);
	if (!tpALifeDynamicObject)
	{
		log_skipped(info, "its class is not an A-Life object class");
		F_entity_Destroy(tpSE_Abstract);
		return nullptr;
	}

	NET_Packet tNetPacket;
	// Spawn
	tNetPacket.B.count = frames.spawn_size;
	CopyMemory(tNetPacket.B.data, frames.spawn, frames.spawn_size);
	{
		const NET_PacketReadScope read_scope("saved spawn", info.name, info.section, info.id);
		tpALifeDynamicObject->Spawn_Read(tNetPacket);
	}
	if (tpALifeDynamicObject->ID == invalid_id)
	{
		log_skipped(tpALifeDynamicObject, "its object id is invalid");
		F_entity_Destroy(tpSE_Abstract);
		if (damaged)
			*damaged = true;
		return nullptr;
	}

	// Update
	u16 u_id;
	tNetPacket.B.count = frames.update_size;
	CopyMemory(tNetPacket.B.data, frames.update, frames.update_size);
	tNetPacket.r_begin(u_id);
	{
		const NET_PacketReadScope read_scope("saved update", tpALifeDynamicObject->name_replace(), info.section, tpALifeDynamicObject->ID);
		tpALifeDynamicObject->UPDATE_Read(tNetPacket);
	}

	return (tpALifeDynamicObject);
}

// Items whose owner was skipped would make register_object() attach them to a
// missing parent. Drop them, and anything they hold, with a log line each.
u32 CALifeObjectRegistry::drop_orphans()
{
	std::map<u16, u16> parents;
	for (const auto& entry : m_objects)
		parents.emplace(entry.first, entry.second->ID_Parent);

	const std::map<u16, orphan_reason> orphans = find_orphans(parents);
	for (const auto& orphan : orphans)
	{
		const OBJECT_REGISTRY::iterator I = m_objects.find(orphan.first);
		log_skipped(I->second, describe(orphan.second));
		CSE_Abstract* abstract = I->second;
		F_entity_Destroy(abstract);
		m_object_by_id[I->first] = nullptr;
		m_objects.erase(I);
	}
	return u32(orphans.size());
}

bool CALifeObjectRegistry::load(IReader& file_stream)
{
	Msg("* Loading objects...");
	if (!file_stream.find_chunk(OBJECT_CHUNK_DATA) || file_stream.elapsed() < int(sizeof(u32)))
	{
		Msg("! Corrupted saved game: cannot find valid OBJECT_CHUNK_DATA");
		return false;
	}

	m_objects.clear();
	m_object_by_id.fill(nullptr);

	u32 count = file_stream.r_u32();
	if (!plausible_count(count, size_t(file_stream.elapsed())))
	{
		Msg("! Corrupted saved game: invalid object count %u", count);
		return false;
	}

	u32 skipped = 0, damaged_records = 0;
	for (u32 I = 0; I < count; ++I)
	{
		bool corrupted = false, damaged = false;
		CSE_ALifeDynamicObject* tpSE_Abstract = get_object(file_stream, &corrupted, &damaged);
		if (corrupted)
			return false;

		if (damaged && ++damaged_records > max_damaged_records)
		{
			Msg("! Corrupted saved game: more than %u damaged object records (at %u of %u); the object data is out of step",
				max_damaged_records, I + 1, count);
			return false;
		}

		if (!tpSE_Abstract)
		{
			++skipped;
			continue;
		}

		const OBJECT_REGISTRY::const_iterator present = m_objects.find(tpSE_Abstract->ID);
		if (present != m_objects.end())
		{
			string256 reason;
			xr_sprintf(reason, "object '%.96s' [%.64s] already has its id", present->second->name_replace(), present->second->s_name.c_str());
			log_skipped(tpSE_Abstract, reason);
			CSE_Abstract* abstract = tpSE_Abstract;
			F_entity_Destroy(abstract);
			++skipped;
			if (++damaged_records > max_damaged_records)
			{
				Msg("! Corrupted saved game: more than %u damaged object records; the object data is out of step", max_damaged_records);
				return false;
			}
			continue;
		}

		add(tpSE_Abstract);
	}

	skipped += drop_orphans();

	if (skipped)
		Msg("! Save load: %u of %u saved objects skipped (lines above); %u loaded", skipped, count, u32(m_objects.size()));
	Msg("* %d objects are successfully loaded", m_objects.size());
	return true;
}
