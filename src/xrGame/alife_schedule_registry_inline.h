////////////////////////////////////////////////////////////////////////////
//	Module 		: alife_schedule_registry_inline.h
//	Created 	: 15.01.2003
//  Modified 	: 12.05.2004
//	Author		: Dmitriy Iassenev
//	Description : ALife schedule registry inline functions
////////////////////////////////////////////////////////////////////////////

#pragma once

IC CALifeScheduleRegistry::CALifeScheduleRegistry()
{
	m_objects_per_update = 1;
	m_unloading = false;
	m_time_limit = 0.f;
}

IC const u32& CALifeScheduleRegistry::objects_per_update() const
{
	return (m_objects_per_update);
}

IC void CALifeScheduleRegistry::objects_per_update(const u32& objects_per_update)
{
	m_objects_per_update = objects_per_update;
}

IC const float& CALifeScheduleRegistry::time_limit() const
{
	return (m_time_limit);
}

// Upstream's scheduled_time_limit (alife.ltx, default 0 = off). Our update() in
// alife_schedule_registry.cpp keeps its own time budget and does not read this value.
IC void CALifeScheduleRegistry::time_limit(const float& time_limit)
{
	m_time_limit = time_limit;
}
IC CSE_ALifeSchedulable* CALifeScheduleRegistry::object(const ALife::_OBJECT_ID& id, bool no_assert) const
{
	_const_iterator I = objects().find(id);
	if (I == objects().end())
	{
		THROW2(no_assert, "The spesified object hasn't been found in the schedule registry!");
		return (0);
	}
	return ((*I).second);
}
