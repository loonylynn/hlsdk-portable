/*
 * One native engine classname adapts package definitions to GoldSrc's
 * existing player-weapon inventory and prediction contract.
 */
#include "extdll.h"
#include "util.h"
#include "cbase.h"
#include "player.h"
#include "weapons.h"
#include "weapon_framework_weapon.h"
#include "weapon_behavior.h"
#include <string.h>

#ifndef CLIENT_DLL
// Save-game field descriptors belong to the authoritative server DLL. The
// client-side prediction copy of this class must not reference CSave/CRestore
// implementation functions, which are not part of the client DLL.
TYPEDESCRIPTION CFrameworkWeapon::m_SaveData[] =
{
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.version, FIELD_INTEGER),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.lifecycle, FIELD_INTEGER),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.reload, FIELD_INTEGER),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.loadedAmmo, FIELD_INTEGER),
#if CLIENT_WEAPONS
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.nextPrimaryAttackTime, FIELD_FLOAT),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.nextSecondaryAttackTime, FIELD_FLOAT),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.nextIdleTime, FIELD_FLOAT),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.actionStartTime, FIELD_FLOAT),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.actionEndTime, FIELD_FLOAT),
#else
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.nextPrimaryAttackTime, FIELD_TIME),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.nextSecondaryAttackTime, FIELD_TIME),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.nextIdleTime, FIELD_TIME),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.actionStartTime, FIELD_TIME),
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.actionEndTime, FIELD_TIME),
#endif
	DEFINE_FIELD(CFrameworkWeapon, m_runtimeState.actionSequence, FIELD_INTEGER),
};
#endif

namespace
{
	class CFrameworkWeaponActionHost : public WeaponFramework::IWeaponActionHost
	{
	public:
		explicit CFrameworkWeaponActionHost(CFrameworkWeapon &weapon)
			: m_weapon(weapon)
		{
		}

		int GetReserveAmmo(const char *ammoName) const
		{
			if (!m_weapon.m_pPlayer || !ammoName || !ammoName[0])
				return 0;

			const int ammoIndex = CBasePlayer::GetAmmoIndex(ammoName);
			if (ammoIndex < 0 || ammoIndex >= MAX_AMMO_SLOTS)
				return 0;
			return m_weapon.m_pPlayer->m_rgAmmo[ammoIndex];
		}

		bool ConsumeReserveAmmo(const char *ammoName, int amount)
		{
			if (amount <= 0 || GetReserveAmmo(ammoName) < amount)
				return false;

			const int ammoIndex = CBasePlayer::GetAmmoIndex(ammoName);
			if (ammoIndex < 0 || ammoIndex >= MAX_AMMO_SLOTS)
				return false;

			m_weapon.m_pPlayer->m_rgAmmo[ammoIndex] -= amount;
			NotifyAmmoChanged();
			return true;
		}

		bool FireHitscan(const WeaponFramework::WeaponHitscanRequest &request)
		{
			if (!m_weapon.m_pPlayer || request.bulletType <= 0 ||
				request.pellets <= 0 || request.range <= 0.0f || request.damage <= 0.0f)
				return false;

			CBasePlayer *player = m_weapon.m_pPlayer;
			player->m_iWeaponVolume = LOUD_GUN_VOLUME;
			player->m_iWeaponFlash = NORMAL_GUN_FLASH;

			const Vector source = player->GetGunPosition();
			const Vector aiming = player->GetAutoaimVector(AUTOAIM_10DEGREES);
			const float spread = request.spread;
			player->FireBulletsPlayer((ULONG)request.pellets, source, aiming,
				Vector(spread, spread, spread), request.range, request.bulletType,
				0, (int)request.damage, player->pev, player->random_seed);
			return true;
		}

		void PlayAnimation(const char *activityName)
		{
			const WeaponFramework::WeaponDefinition *definition = m_weapon.GetDefinition();
			if (definition && activityName && strcmp(activityName, "fire") == 0)
				m_weapon.SendWeaponAnim(definition->GetFireAnimation(),
					m_weapon.UseDecrement() ? 1 : 0);
		}

		void PlaySound(const char *soundEvent)
		{
			if (!m_weapon.m_pPlayer || !soundEvent || !soundEvent[0])
				return;
			if (strcmp(soundEvent, "empty") == 0)
				m_weapon.PlayEmptySound();
			else
				EMIT_SOUND(ENT(m_weapon.m_pPlayer->pev), CHAN_WEAPON,
					soundEvent, 1.0, ATTN_NORM);
		}

		void EmitEffect(const char *effectName)
		{
			if (m_weapon.m_pPlayer && effectName &&
				strcmp(effectName, "muzzle_flash") == 0)
				m_weapon.m_pPlayer->pev->effects |= EF_MUZZLEFLASH;
		}

		void SetOwnerAttackAnimation()
		{
			if (m_weapon.m_pPlayer)
				m_weapon.m_pPlayer->SetAnimation(PLAYER_ATTACK1);
		}

		bool IsOwnerUnderwater() const
		{
			return m_weapon.m_pPlayer && m_weapon.m_pPlayer->pev->waterlevel == 3;
		}

		void NotifyAmmoChanged()
		{
#ifndef CLIENT_DLL
			if (m_weapon.m_pPlayer)
				m_weapon.m_pPlayer->TabulateAmmo();
#endif
		}

	private:
		CFrameworkWeapon &m_weapon;
	};
}

#ifndef CLIENT_DLL
LINK_ENTITY_TO_CLASS(weapon_framework, CFrameworkWeapon)
#endif

CFrameworkWeapon::CFrameworkWeapon()
{
	// CBasePlayerWeapon is a legacy POD-style entity. Initialize every field
	// the generic adapter reads instead of depending on engine allocator state.
	m_pPlayer = NULL;
	m_pNext = NULL;
	m_iId = 0;

	m_iPlayEmptySound = 0;
	m_fFireOnEmpty = FALSE;
	m_flPumpTime = 0.0f;
	m_fInSpecialReload = FALSE;
	m_flNextPrimaryAttack = 0.0f;
	m_flNextSecondaryAttack = 0.0f;
	m_flTimeWeaponIdle = 0.0f;
	m_iPrimaryAmmoType = 0;
	m_iSecondaryAmmoType = 0;
	m_iClip = 0;
	m_iClientClip = 0;
	m_iClientWeaponState = 0;
	m_fInReload = FALSE;
	m_iDefaultAmmo = 0;
	m_flPrevPrimaryAttack = 0.0f;
	m_flLastFireTime = 0.0f;

	m_definitionName[0] = '\0';
	m_runtimeState.Reset(0);
}
void CFrameworkWeapon::SetDefinitionId(int id)
{
	m_iId = id;
	m_definitionName[0] = '\0';
	ResetRuntimeState();
}
const WeaponFramework::WeaponDefinition *CFrameworkWeapon::GetDefinition() const
{
	const WeaponFramework::WeaponRegistry &registry = WeaponFramework::GetRegistry();
	const WeaponFramework::WeaponDefinition *definition = NULL;
	if (m_iId > 0) definition = registry.FindById(m_iId);
	if (!definition && m_definitionName[0]) definition = registry.FindByName(m_definitionName);
	return definition;
}
void CFrameworkWeapon::KeyValue(KeyValueData *pkvd)
{
	if (FStrEq(pkvd->szKeyName, "weapon_name"))
	{
		const size_t length = pkvd->szValue ? strlen(pkvd->szValue) : 0;
		if (length > 0 && length < sizeof(m_definitionName)) memcpy(m_definitionName, pkvd->szValue, length + 1);
		else m_definitionName[0] = '\0';
		pkvd->fHandled = TRUE;
		return;
	}
	CBaseEntity::KeyValue(pkvd);
}
void CFrameworkWeapon::Precache(void)
{
	const WeaponFramework::WeaponDefinition *definition = GetDefinition();
	if (!definition) return;
	if (definition->GetViewModel()) PRECACHE_MODEL(definition->GetViewModel());
	if (definition->GetWorldModel()) PRECACHE_MODEL(definition->GetWorldModel());
	if (definition->GetPlayerModel()) PRECACHE_MODEL(definition->GetPlayerModel());
	if (definition->GetFireSound()) PRECACHE_SOUND(definition->GetFireSound());
}
void CFrameworkWeapon::Spawn(void)
{
	// GiveNamedItem places an assigned ID in iuser4 before DispatchSpawn.
	if (pev->iuser4 >= WeaponFramework::FirstAddonWeaponId &&
		pev->iuser4 <= WeaponFramework::LastAddonWeaponId)
		m_iId = pev->iuser4;
	const WeaponFramework::WeaponDefinition *definition = GetDefinition();
	if (!definition || definition->GetId() < WeaponFramework::FirstAddonWeaponId ||
		definition->GetId() > WeaponFramework::LastAddonWeaponId ||
		definition->GetActionType() != WeaponFramework::WeaponActionHitscan)
	{
#ifndef CLIENT_DLL
		ALERT(at_console, "WeaponFramework: unsupported weapon_framework entity; check weapon_name\n");
		UTIL_Remove(this);
#endif
		return;
	}
	m_iId = definition->GetId();
	pev->iuser4 = definition->GetId();
	m_iDefaultAmmo = definition->GetDefaultAmmo();
	m_iClip = 0;
	m_fInReload = FALSE;
	ResetRuntimeState();
#ifdef CLIENT_DLL
	pev->classname = MAKE_STRING(definition->GetEntityClassname());
#else
	if (!CBasePlayerItem::ItemInfoArray[definition->GetId()].pszName)
	{
		ALERT(at_console, "WeaponFramework: %s is unavailable because its ammo types could not be registered\n",
			definition->GetEntityClassname());
		UTIL_Remove(this);
		return;
	}
	Precache();
	if (!definition->GetWorldModel()) { UTIL_Remove(this); return; }
	SET_MODEL(ENT(pev), definition->GetWorldModel());
	pev->fuser1 = UTIL_WeaponTimeBase();
	FallInit();
#endif
}
int CFrameworkWeapon::GetItemInfo(ItemInfo *p)
{
	const WeaponFramework::WeaponDefinition *definition = GetDefinition();
	if (!definition || !p) return 0;
	p->pszName = definition->GetEntityClassname();
	p->pszAmmo1 = definition->GetPrimaryAmmoType();
	p->iMaxAmmo1 = definition->GetPrimaryAmmoMax();
	p->pszAmmo2 = definition->GetSecondaryAmmoType();
	p->iMaxAmmo2 = definition->GetSecondaryAmmoMax();
	p->iMaxClip = definition->GetClipSize();
	p->iSlot = definition->GetSlot();
	p->iPosition = definition->GetPosition();
	p->iFlags = definition->GetFlags();
	p->iId = definition->GetId();
	p->iWeight = definition->GetWeight();
	m_iId = definition->GetId();
	return 1;
}
int CFrameworkWeapon::AddToPlayer(CBasePlayer *pPlayer)
{
	if (!CBasePlayerWeapon::AddToPlayer(pPlayer)) return FALSE;
	MESSAGE_BEGIN(MSG_ONE, gmsgWeapPickup, NULL, pPlayer->pev);
		WRITE_BYTE(m_iId);
	MESSAGE_END();
	return TRUE;
}
int CFrameworkWeapon::iItemSlot(void)
{
	const WeaponFramework::WeaponDefinition *definition = GetDefinition();
	if (!definition) return 0;
	return Q_min(definition->GetSlot() + 1, MAX_ITEM_TYPES - 1);
}
BOOL CFrameworkWeapon::Deploy(void)
{
	const WeaponFramework::WeaponDefinition *definition = GetDefinition();
	if (!definition || !definition->GetViewModel()) return FALSE;
	const char *playerModel = definition->GetPlayerModel() ? definition->GetPlayerModel() : "";
	const BOOL deployed = DefaultDeploy(definition->GetViewModel(), playerModel,
		definition->GetDrawAnimation(), "onehanded", UseDecrement() ? 1 : 0);
	if (deployed)
	{
		m_runtimeState.reload = WeaponFramework::WeaponReloadNone;
		m_runtimeState.lifecycle = WeaponFramework::WeaponLifecycleReady;
		m_runtimeState.loadedAmmo = m_iClip;
		m_runtimeState.nextPrimaryAttackTime = m_flNextPrimaryAttack;
		m_runtimeState.nextSecondaryAttackTime = m_flNextSecondaryAttack;
		m_runtimeState.nextIdleTime = m_flTimeWeaponIdle;
	}
	return deployed;
}

void CFrameworkWeapon::Holster(int skiplocal)
{
	m_runtimeState.lifecycle = WeaponFramework::WeaponLifecycleHolstered;
	CBasePlayerWeapon::Holster(skiplocal);
}

void CFrameworkWeapon::ItemPostFrame(void)
{
	// The base GoldSrc frame loop still owns input ordering and reload
	// completion. Keep the persistent instance state synchronized around it.
	SyncRuntimeStateFromLegacy();
	CBasePlayerWeapon::ItemPostFrame();
	SyncRuntimeStateFromLegacy();
}

void CFrameworkWeapon::PrimaryAttack(void)
{
	const WeaponFramework::WeaponDefinition *definition = GetDefinition();
	if (!definition || !m_pPlayer) return;
	SyncRuntimeStateFromLegacy();
	if (m_iClip <= 0)
	{
		if (m_iPrimaryAmmoType >= 0 && m_iPrimaryAmmoType < MAX_AMMO_SLOTS && m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] > 0) Reload();
		else { PlayEmptySound(); m_flNextPrimaryAttack = UTIL_WeaponTimeBase() + 0.2f; }
		return;
	}

	const WeaponFramework::WeaponBehavior *behavior =
		WeaponFramework::GetBehaviorRegistry().FindForDefinition(*definition);
	if (behavior)
	{
		WeaponFramework::WeaponBehaviorContext context;
		CFrameworkWeaponActionHost actionHost(*this);

		context.definition = definition;
		context.instance = &m_runtimeState;
		context.host = &actionHost;
		context.input.primaryDown = (m_pPlayer->pev->button & IN_ATTACK) != 0;
		context.input.primaryPressed = (m_pPlayer->m_afButtonPressed & IN_ATTACK) != 0;
		context.input.primaryReleased = (m_pPlayer->m_afButtonReleased & IN_ATTACK) != 0;
		context.currentTime = UTIL_WeaponTimeBase();
		context.frameTime = gpGlobals->frametime;
#ifndef CLIENT_DLL
		context.authoritative = true;
#else
		context.authoritative = false;
#endif
		context.predicting = UseDecrement() ? true : false;

		if (behavior->PrimaryAttack(context))
			AddWeaponHeat( GetWeaponHeatPerShot() );
		SyncLegacyStateFromRuntime();
		return;
	}

	if (!definition->IsAutomatic() && !(m_pPlayer->m_afButtonPressed & IN_ATTACK)) return;
	--m_iClip;
#ifndef CLIENT_DLL
	m_pPlayer->TabulateAmmo();
#endif
	m_pPlayer->m_iWeaponVolume = LOUD_GUN_VOLUME;
	m_pPlayer->m_iWeaponFlash = NORMAL_GUN_FLASH;
	const Vector source = m_pPlayer->GetGunPosition();
	const Vector aiming = m_pPlayer->GetAutoaimVector(AUTOAIM_10DEGREES);
	const float spread = definition->GetSpread();
	m_pPlayer->FireBulletsPlayer((ULONG)definition->GetPellets(), source, aiming, Vector(spread, spread, spread),
		(float)definition->GetRange(), definition->GetBulletType(), 0, definition->GetDamage(), m_pPlayer->pev, m_pPlayer->random_seed);
	m_pPlayer->pev->effects |= EF_MUZZLEFLASH;
	m_pPlayer->SetAnimation(PLAYER_ATTACK1);
	SendWeaponAnim(definition->GetFireAnimation(), UseDecrement() ? 1 : 0);
	AddWeaponHeat( GetWeaponHeatPerShot() );
	if (definition->GetFireSound()) EMIT_SOUND(ENT(m_pPlayer->pev), CHAN_WEAPON, definition->GetFireSound(), 1.0, ATTN_NORM);
	m_flNextPrimaryAttack = UTIL_WeaponTimeBase() + definition->GetFireRate();
	m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 1.0f;
	if (m_iClip == 0 && m_iPrimaryAmmoType >= 0 && m_iPrimaryAmmoType < MAX_AMMO_SLOTS && m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] <= 0)
		m_pPlayer->SetSuitUpdate("!HEV_AMO0", FALSE, 0);
}
void CFrameworkWeapon::Reload(void)
{
	const WeaponFramework::WeaponDefinition *definition = GetDefinition();
	if (!definition || !m_pPlayer || m_iClip >= iMaxClip()) return;
	if (DefaultReload(iMaxClip(), definition->GetReloadAnimation(), definition->GetReloadTime()))
	{
		m_runtimeState.reload = WeaponFramework::WeaponReloadStarting;
		m_runtimeState.lifecycle = WeaponFramework::WeaponLifecycleReloading;
		m_runtimeState.actionStartTime = UTIL_WeaponTimeBase();
		m_runtimeState.actionEndTime = m_pPlayer->m_flNextAttack;
		SyncRuntimeStateFromLegacy();
	}
}

void CFrameworkWeapon::ResetRuntimeState(void)
{
	m_runtimeState.Reset(m_iClip);
	m_runtimeState.nextPrimaryAttackTime = m_flNextPrimaryAttack;
	m_runtimeState.nextSecondaryAttackTime = m_flNextSecondaryAttack;
	m_runtimeState.nextIdleTime = m_flTimeWeaponIdle;
}

void CFrameworkWeapon::SyncRuntimeStateFromLegacy(void)
{
	const float currentTime = UTIL_WeaponTimeBase();

	if (!m_runtimeState.IsValid())
		m_runtimeState.Reset(m_iClip);

	m_runtimeState.loadedAmmo = m_iClip;
	m_runtimeState.nextPrimaryAttackTime = m_flNextPrimaryAttack;
	m_runtimeState.nextSecondaryAttackTime = m_flNextSecondaryAttack;
	m_runtimeState.nextIdleTime = m_flTimeWeaponIdle;

	if (m_fInReload)
	{
		m_runtimeState.reload = WeaponFramework::WeaponReloadInProgress;
		m_runtimeState.lifecycle = WeaponFramework::WeaponLifecycleReloading;
		return;
	}

	m_runtimeState.reload = WeaponFramework::WeaponReloadNone;

	// Primary-action end time is the GoldSrc attack timer. It is already
	// replicated by weapon_data_t, so re-read it after client prediction
	// reconciliation instead of trusting a stale copy in the runtime block.
	if (m_runtimeState.lifecycle == WeaponFramework::WeaponLifecyclePrimaryAction)
		m_runtimeState.actionEndTime = m_flNextPrimaryAttack;

	const bool activeWeapon = m_pPlayer && m_pPlayer->m_pActiveItem == this;
	if (m_runtimeState.lifecycle == WeaponFramework::WeaponLifecycleUnowned ||
		m_runtimeState.lifecycle == WeaponFramework::WeaponLifecycleDeploying ||
		m_runtimeState.lifecycle == WeaponFramework::WeaponLifecycleReloading ||
		(m_runtimeState.lifecycle == WeaponFramework::WeaponLifecycleHolstered && activeWeapon) ||
		((m_runtimeState.lifecycle == WeaponFramework::WeaponLifecyclePrimaryAction ||
		  m_runtimeState.lifecycle == WeaponFramework::WeaponLifecycleSecondaryAction ||
		  m_runtimeState.lifecycle == WeaponFramework::WeaponLifecycleBusy) &&
		 currentTime >= m_runtimeState.actionEndTime))
	{
		m_runtimeState.lifecycle = activeWeapon ?
			WeaponFramework::WeaponLifecycleReady :
			WeaponFramework::WeaponLifecycleHolstered;
	}
}

void CFrameworkWeapon::SyncLegacyStateFromRuntime(void)
{
	m_iClip = m_runtimeState.loadedAmmo;
	m_flNextPrimaryAttack = m_runtimeState.nextPrimaryAttackTime;
	m_flNextSecondaryAttack = m_runtimeState.nextSecondaryAttackTime;
	m_flTimeWeaponIdle = m_runtimeState.nextIdleTime;
}

#ifndef CLIENT_DLL
int CFrameworkWeapon::Save(CSave &save)
{
	SyncRuntimeStateFromLegacy();
	if (!CBasePlayerWeapon::Save(save))
		return 0;
	return save.WriteFields("CFrameworkWeapon", this, m_SaveData, ARRAYSIZE(m_SaveData));
}

int CFrameworkWeapon::Restore(CRestore &restore)
{
	if (!CBasePlayerWeapon::Restore(restore))
		return 0;
	if (!restore.ReadFields("CFrameworkWeapon", this, m_SaveData, ARRAYSIZE(m_SaveData)))
	{
		// Older save files have no CFrameworkWeapon field block. ReadFields
		// rewinds when the class marker is absent, so rebuild from the legacy
		// fields restored by CBasePlayerWeapon.
		ResetRuntimeState();
		SyncRuntimeStateFromLegacy();
		return 1;
	}

	if (!m_runtimeState.IsValid())
	{
		// Saves made before the runtime-state block existed can still be
		// upgraded from the legacy clip/timer/reload fields.
		ResetRuntimeState();
		SyncRuntimeStateFromLegacy();
	}
	else
	{
		SyncLegacyStateFromRuntime();
		m_fInReload = m_runtimeState.reload == WeaponFramework::WeaponReloadStarting ||
			m_runtimeState.reload == WeaponFramework::WeaponReloadInProgress ||
			m_runtimeState.reload == WeaponFramework::WeaponReloadFinishing;
	}
	return 1;
}
#else
// The client keeps the same virtual interface for its prediction copy, but
// engine save/restore is authoritative and implemented only by the server.
int CFrameworkWeapon::Save(CSave &)
{
	return 1;
}

int CFrameworkWeapon::Restore(CRestore &)
{
	return 1;
}
#endif

void CFrameworkWeapon::WeaponIdle(void)
{
	const WeaponFramework::WeaponDefinition *definition = GetDefinition();
	if (!definition || !m_pPlayer) return;
	ResetEmptySound();
	if (m_flTimeWeaponIdle > UTIL_WeaponTimeBase()) return;
	SendWeaponAnim(definition->GetIdleAnimation(), UseDecrement() ? 1 : 0);
	m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 3.0f;
}
#ifndef CLIENT_DLL
extern bool AddAmmoNamesToAmmoRegistry(const char *szAmmoName1, const char *szAmmoName2);
void WeaponFramework_PrecacheAddonWeapons(void)
{
	for (int id = WeaponFramework::FirstAddonWeaponId; id <= WeaponFramework::LastAddonWeaponId; ++id)
	{
		const WeaponFramework::WeaponDefinition *definition = WeaponFramework::GetRegistry().FindById(id);
		if (!definition || definition->GetActionType() != WeaponFramework::WeaponActionHitscan) continue;
		CFrameworkWeapon preview;
		ItemInfo info = {};
		preview.SetDefinitionId(id);
		preview.Precache();
		if (!preview.GetItemInfo(&info)) continue;

		const bool ammoReady = AddAmmoNamesToAmmoRegistry(info.pszAmmo1, info.pszAmmo2);

		if (!ammoReady)
		{
			ALERT(at_console, "WeaponFramework: skipping %s because the GoldSrc ammo table is full\n",
				definition->GetName());
			continue;
		}

		CBasePlayerItem::ItemInfoArray[id] = info;
	}
}
#endif
