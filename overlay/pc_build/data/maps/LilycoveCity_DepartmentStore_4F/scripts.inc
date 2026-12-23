LilycoveCity_DepartmentStore_4F_MapScripts::
	.byte 0

LilycoveCity_DepartmentStore_4F_EventScript_Gentleman::
	msgbox LilycoveCity_DepartmentStore_4F_Text_AttackOrDefenseTM, MSGBOX_NPC
	end

LilycoveCity_DepartmentStore_4F_EventScript_Woman::
	msgbox LilycoveCity_DepartmentStore_4F_Text_FiftyDifferentTMs, MSGBOX_NPC
	end

LilycoveCity_DepartmentStore_4F_EventScript_Youngster::
	msgbox LilycoveCity_DepartmentStore_4F_Text_PokemonOnlyHaveFourMoves, MSGBOX_NPC
	end

LilycoveCity_DepartmentStore_4F_EventScript_ClerkLeft::
	lock
	faceplayer
	message gText_HowMayIServeYou
	waitmessage
	pokemart LilycoveCity_DepartmentStore_4F_Pokemart_AttackTMs
	msgbox gText_PleaseComeAgain, MSGBOX_DEFAULT
	release
	end

	.align 2
LilycoveCity_DepartmentStore_4F_Pokemart_AttackTMs:
	.short ITEM_TM_FOCUS_PUNCH
	.short ITEM_TM_DRAGON_CLAW
	.short ITEM_TM_WATER_PULSE
	.short ITEM_TM_BULLET_SEED
	.short ITEM_TM_HIDDEN_POWER
	.short ITEM_TM_ICE_BEAM
	.short ITEM_TM_BLIZZARD
	.short ITEM_TM_HYPER_BEAM
	.short ITEM_TM_GIGA_DRAIN
	.short ITEM_TM_FRUSTRATION
	.short ITEM_TM_SOLAR_BEAM
	.short ITEM_TM_IRON_TAIL
	.short ITEM_TM_THUNDERBOLT
	.short ITEM_TM_THUNDER
	.short ITEM_TM_EARTHQUAKE
	.short ITEM_TM_RETURN
	.short ITEM_TM_DIG
	.short ITEM_TM_PSYCHIC
	.short ITEM_TM_SHADOW_BALL
	.short ITEM_TM_BRICK_BREAK
	.short ITEM_TM_SHOCK_WAVE
	.short ITEM_TM_FLAMETHROWER
	.short ITEM_TM_SLUDGE_BOMB
	.short ITEM_TM_FIRE_BLAST
	.short ITEM_TM_ROCK_TOMB
	.short ITEM_TM_AERIAL_ACE
	.short ITEM_TM_FACADE
	.short ITEM_TM_SECRET_POWER
	.short ITEM_TM_THIEF
	.short ITEM_TM_STEEL_WING
	.short ITEM_TM_OVERHEAT
	pokemartlistend

LilycoveCity_DepartmentStore_4F_EventScript_ClerkRight::
	lock
	faceplayer
	message gText_HowMayIServeYou
	waitmessage
	pokemart LilycoveCity_DepartmentStore_4F_Pokemart_StatusTMs
	msgbox gText_PleaseComeAgain, MSGBOX_DEFAULT
	release
	end

	.align 2
LilycoveCity_DepartmentStore_4F_Pokemart_StatusTMs:
	.short ITEM_TM_CALM_MIND
	.short ITEM_TM_ROAR
	.short ITEM_TM_TOXIC
	.short ITEM_TM_HAIL
	.short ITEM_TM_BULK_UP
	.short ITEM_TM_SUNNY_DAY
	.short ITEM_TM_TAUNT
	.short ITEM_TM_LIGHT_SCREEN
	.short ITEM_TM_PROTECT
	.short ITEM_TM_RAIN_DANCE
	.short ITEM_TM_SAFEGUARD
	.short ITEM_TM_DOUBLE_TEAM
	.short ITEM_TM_REFLECT
	.short ITEM_TM_SANDSTORM
	.short ITEM_TM_TORMENT
	.short ITEM_TM_REST
	.short ITEM_TM_ATTRACT
	.short ITEM_TM_SKILL_SWAP
	.short ITEM_TM_SNATCH
	pokemartlistend

LilycoveCity_DepartmentStore_4F_Text_AttackOrDefenseTM:
	.string "Hmm…\p"
	.string "An attacking move…\n"
	.string "Or a defensive move…\p"
	.string "It's no easy matter to decide which TM\n"
	.string "moves should be taught to POKéMON…$"

LilycoveCity_DepartmentStore_4F_Text_FiftyDifferentTMs:
	.string "There are so many different kinds of\n"
	.string "TM moves.\p"
	.string "A catalog I read said there are fifty\n"
	.string "different kinds.$"

LilycoveCity_DepartmentStore_4F_Text_PokemonOnlyHaveFourMoves:
	.string "I'd like to get all the different TMs,\n"
	.string "but a POKéMON learns only four moves.$"

