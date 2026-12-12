void() W_SetCurrentAmmo;
void() W_SetCurrentWeapon;
void() ring_touch;
void()puzzle_touch;
/* ALL LIGHTS SHOULD BE 0 1 0 IN COLOR ALL OTHER ITEMS SHOULD
BE .8 .3 .4 IN COLOR */


void() SUB_regen =
{
	self.model = self.mdl;		// restore original model
	self.solid = SOLID_TRIGGER;	// allow it to be touched again
	sound (self, CHAN_VOICE, "items/itmspawn.wav", 1, ATTN_NORM);	// play respawn sound
	setorigin (self, self.origin);
};

/*
void ItemHitFloorWait ()
{
//	dprint("Waiting to hit\n");
	if(self.flags&FL_ONGROUND||(pointcontents(self.origin-'0 0 38')==CONTENT_SOLID&&self.velocity_z<=0))
	{
		traceline(self.origin,self.origin-'0 0 38',TRUE,self);
		self.flags(+)FL_ITEM;		// make extra wide
		self.velocity='0 0 0';
		self.solid=SOLID_TRIGGER;
		if(self.touch==puzzle_touch)
		{
			setorigin(self,trace_endpos+'0 0 28');
			setsize (self, '-8 -8 -28', '8 8 8');
		}
		else 
		{
			setorigin(self,trace_endpos+'0 0 38');
			setsize (self, '-8 -8 -38', '8 8 24');
		}
		self.nextthink=-1;
		return;
	}
	thinktime self : 0.05;
}
*/

/*
============
PlaceItem

plants the object on the floor
============
*/
void() PlaceItem =
{
	float oldz;
	float oldHull;

	self.mdl = self.model;		// so it can be restored on respawn
	self.flags(+)FL_ITEM;		// make extra wide
	self.solid = SOLID_TRIGGER;
	self.movetype = MOVETYPE_TOSS;
	setsize (self, self.mins,self.maxs);
	self.velocity = '0 0 0';
	self.origin_z = self.origin_z + 6;
	oldz = self.origin_z;
	if(!self.spawnflags&FLOATING)
	{
		oldHull=self.hull;
		self.hull = HULL_POINT;
		if(!droptofloor())
		{
			dprint ("Item :");
			dprint (self.classname);
			dprint (" fell out of level at ");
			dprint (vtos(self.origin));
			dprint ("\n");
			remove(self);
			return;
		}
		self.hull=oldHull;
		if(self.touch==puzzle_touch)
		{
			if(self.puzzle_id=="scept"&&mapname=="egypt5")
			{
				setorigin(self,self.origin+'0 0 28');
				setsize (self, '-1 -1 -28', '1 1 0');
			}
			else
			{
				setorigin(self,self.origin+'0 0 28');
				setsize (self, '-8 -8 -28', '8 8 8');
			}
		}
		else
		{
			setorigin(self,self.origin+'0 0 38');
			setsize (self, '-8 -8 -38', '8 8 24');
		}
	}
	else
		self.movetype = MOVETYPE_NONE;	
};

/*
============
StartItem

Sets the clipping size and plants the object on the floor
============
*/
void() StartItem =
{
	if (self.owner)  // Spawned by the backpack function
	{
		self.movetype = MOVETYPE_PUSHPULL;
		if(self.touch==puzzle_touch)
			setsize (self, '-8 -8 -28', '8 8 8');
		else 
			setsize (self, '-16 -16 -38', '16 16 24');
		if(self.think!=SUB_Remove&&self.owner.classname=="player"&&self.model!="models/bag.mdl")
		{
			self.think=SUB_Remove;
			thinktime self : 30;//Go away after 30 sec if thrown by player & not a backpack
		}
	}
	else
	{
		self.nextthink = time + 0.2;	// items start after other solids
		self.think = PlaceItem;
	}
};

/*
//=========================================================================

//HEALTH BOX

//=========================================================================
//
// T_Heal: add health to an entity, limiting health to max_health
// "ignore" will ignore max_health limit
//
float (entity e, float healamount, float ignore) T_Heal =
{
	if (e.health <= 0)
		return 0;
	if ((!ignore) && (e.health >= other.max_health))
		return 0;
	healamount = ceil(healamount);

	e.health = e.health + healamount;
	if ((!ignore) && (e.health >= other.max_health))
		e.health = other.max_health;
		
	if (e.health > 250)
		e.health = 250;
	return 1;
};


//QUAK-ED item_health (.3 .3 1) (0 0 0) (32 32 32) rotten megahealth
//Health box. Normally gives 25 points. Rotten box heals 5-10 points,
//megahealth will add 100 health, then rot you down to your maximum health limit, one point per second.
//-------------------------FIELDS-------------------------

//--------------------------------------------------------


float	H_ROTTEN = 1;
float	H_MEGA = 2;
void() health_touch;
void() item_megahealth_rot;


//item_megahealth - Added by aleggett for use by the item spawner.
void item_megahealth()
{
	self.touch = health_touch;
//rj	setmodel(self, "maps/b_bh100.bsp");
	self.noise = "items/r_item2.wav";
	self.healamount = 100;
	self.healtype = 2;
	setsize (self, '0 0 0', '0 0 0');
	self.hull=HULL_POINT;
	StartItem ();
}

void() health_touch =
{
	local	float amount;
	local	string	s;
	
	if (other.classname != "player"||other.model=="models/sheep.mdl")
		return;
	
	if (self.healtype == 2) // Megahealth?  Ignore max_health...
	{
		if (other.health >= 250)
			return;
		if (!T_Heal(other, self.healamount, 1))
			return;
	}
	else
	{
		if (!T_Heal(other, self.healamount, 0))
			return;
	}
	
	sprint(other, "You receive ");
	s = ftos(self.healamount);
	sprint(other, s);
	sprint(other, " health\n");
	
// health touch sound
	sound(other, CHAN_ITEM, self.noise, 1, ATTN_NORM);

	stuffcmd (other, "bf\n");
	
	self.model = string_null;
	self.solid = SOLID_NOT;

	// Megahealth = rot down the player's super health
	if (self.healtype == 2)
	{
		other.items (+) IT_SUPERHEALTH;
		self.nextthink = time + 5;
		self.think = item_megahealth_rot;
		self.owner = other;
	}
	else
	{
		if (deathmatch != 2)		// deathmatch 2 is the silly old rules
		{
			if (deathmatch)
				self.nextthink = time + 20;
			self.think = SUB_regen;
		}
	}
	
	activator = other;
	SUB_UseTargets();				// fire all targets / killtargets
};	

void() item_megahealth_rot =
{
	other = self.owner;
	
	if (other.health > other.max_health)
	{
		other.health = other.health - 1;
		self.nextthink = time + 1;
		return;
	}

// it is possible for a player to die and respawn between rots, so don't
// just blindly subtract the flag off
	other.items (-) IT_SUPERHEALTH;
	
	if (deathmatch == 1)	// deathmatch 2 is silly old rules
	{
		self.nextthink = time + 20;
		self.think = SUB_regen;
	}
};
*/

/*
===============================================================================

WEAPONS

===============================================================================
*/

float MAX_INV = 25;

void max_ammo2 (entity AddTo, entity AddFrom)
{
	// FIXME: I assume the max will be different between classes and levels

	if (AddTo.cnt_torch + AddFrom.cnt_torch > MAX_INV)
		AddFrom.cnt_torch = MAX_INV - AddTo.cnt_torch;
	if (AddTo.cnt_h_boost + AddFrom.cnt_h_boost > MAX_INV)
		AddFrom.cnt_h_boost = MAX_INV - AddTo.cnt_h_boost;
	if (AddTo.cnt_sh_boost + AddFrom.cnt_sh_boost > MAX_INV)
		AddFrom.cnt_sh_boost = MAX_INV - AddTo.cnt_sh_boost;
	if (AddTo.cnt_mana_boost + AddFrom.cnt_mana_boost > MAX_INV)
		AddFrom.cnt_mana_boost = MAX_INV - AddTo.cnt_mana_boost;
	if (AddTo.cnt_teleport + AddFrom.cnt_teleport > MAX_INV)
		AddFrom.cnt_teleport = MAX_INV - AddTo.cnt_teleport;
	if (AddTo.cnt_tome + AddFrom.cnt_tome > MAX_INV)
		AddFrom.cnt_tome = MAX_INV - AddTo.cnt_tome;
	if (AddTo.cnt_summon + AddFrom.cnt_summon > MAX_INV)
		AddFrom.cnt_summon = MAX_INV - AddTo.cnt_summon;
	if (AddTo.cnt_invisibility + AddFrom.cnt_invisibility > MAX_INV)
		AddFrom.cnt_invisibility = MAX_INV - AddTo.cnt_invisibility;
	if (AddTo.cnt_glyph + AddFrom.cnt_glyph > MAX_INV)
		AddFrom.cnt_glyph = MAX_INV - AddTo.cnt_glyph;
	if (AddTo.cnt_haste + AddFrom.cnt_haste > MAX_INV)
		AddFrom.cnt_haste = MAX_INV - AddTo.cnt_haste;
	if (AddTo.cnt_blast + AddFrom.cnt_blast > MAX_INV)
		AddFrom.cnt_blast = MAX_INV - AddTo.cnt_blast;
	if (AddTo.cnt_polymorph + AddFrom.cnt_polymorph > MAX_INV)
		AddFrom.cnt_polymorph = MAX_INV - AddTo.cnt_polymorph;
	if (AddTo.cnt_flight + AddFrom.cnt_flight > MAX_INV)
		AddFrom.cnt_flight = MAX_INV - AddTo.cnt_flight;
	if (AddTo.cnt_cubeofforce + AddFrom.cnt_cubeofforce > MAX_INV)
		AddFrom.cnt_cubeofforce = MAX_INV - AddTo.cnt_cubeofforce;
	if (AddTo.cnt_invincibility + AddFrom.cnt_invincibility > MAX_INV)
		AddFrom.cnt_invincibility = MAX_INV - AddTo.cnt_invincibility;

	if (AddTo.bluemana + AddFrom.bluemana > AddTo.max_mana)
		AddFrom.bluemana = AddTo.max_mana - AddTo.bluemana;

	if (AddTo.greenmana + AddFrom.greenmana > AddTo.max_mana)
		AddFrom.greenmana = AddTo.max_mana - AddTo.greenmana;
}

void max_playermana (void)
{
	if (other.bluemana > other.max_mana)
		other.bluemana = other.max_mana;

	if (other.greenmana > other.max_mana)
		other.greenmana = other.max_mana;
}


float(float w) RankForWeapon =
{
	if (w&IT_WEAPON4)
		return 1;
	if (w == IT_WEAPON3)
		return 2;
	if (w == IT_WEAPON2)
		return 3;
	if (w == IT_WEAPON1)
		return 4;
	return 4;
};

/*
=============
Deathmatch_Weapon

Deathmatch weapon change rules for picking up a weapon

=============
*/
void(float old, float new) NewBestWeapon =
{
float or, nr;

// change self.weapon if desired
	or = RankForWeapon (self.weapon);
	nr = RankForWeapon (new);
	if ( nr < or )
		if(new&IT_WEAPON4)
			self.weapon=IT_WEAPON4;
		else
			self.weapon = new;
};

void() W_BestWeapon;

/*
=============
weapon_touch
=============
*/
void weapon_touch (void)
{
	float	new, old;
	entity	stemp;
	float	leave,hadweap;

	if (!other.flags & FL_CLIENT||other.model=="models/sheep.mdl")
		return;

	if (deathmatch == 2 || coop)
	{
		if(other.items&self.items)
			return;
		leave = 1;
	}
	else
		leave = 0;

	new = self.items;
	// Give player weapon and mana
	if (self.classname=="wp_weapon2")
	{
		switch(other.playerclass)
		{
		case CLASS_PALADIN:
			self.netname = STR_VORPAL;
			break;
		case CLASS_CRUSADER:
			self.netname = 	STR_ICESTAFF;
			break;
		case CLASS_NECROMANCER:
			self.netname = 	STR_MAGICMISSILE;
			break;
		case CLASS_SUCCUBUS:
			self.netname = 	STR_ACIDORB;
			break;
		default:	//CLASS_ASSASSIN
			self.netname = 	STR_CROSSBOW;
			break;
		}

		other.bluemana += 25;		
	}
	else if (self.classname=="wp_weapon3")
	{
		switch(other.playerclass)
		{
		case CLASS_PALADIN:
			self.netname = STR_AXE;
			break;
		case CLASS_CRUSADER:
			self.netname = 	STR_METEORSTAFF;
			break;
		case CLASS_NECROMANCER:
			self.netname = 	STR_BONESHARD;
			break;
		case CLASS_SUCCUBUS:
			self.netname = 	STR_FLAMEORB;
			break;
		default:	//CLASS_ASSASSIN
			self.netname = 	STR_GRENADES;
			break;
		}
		other.greenmana += 25;		

	}
	else if (self.classname=="wp_weapon4_head")
	{
		switch(other.playerclass)
		{
		case CLASS_PALADIN:
			self.netname = STR_PURIFIER1;
			break;
		case CLASS_CRUSADER:
			self.netname = 	STR_SUN1;
			break;
		case CLASS_NECROMANCER:
			self.netname = 	STR_RAVENSTAFF1;
			break;
		case CLASS_SUCCUBUS:
			self.netname = 	STR_LIGHTNING1;
			break;
		default:	//CLASS_ASSASSIN
			self.netname = 	STR_SET1;
			break;
		}

		other.bluemana += 25;		
		other.greenmana += 25;	

		if (other.items & IT_WEAPON4_2)
		   new (+) IT_WEAPON4;				

	}
	else if (self.classname=="wp_weapon4_staff")
	{
		switch(other.playerclass)
		{
		case CLASS_PALADIN:
			self.netname = STR_PURIFIER2;
			break;
		case CLASS_CRUSADER:
			self.netname = 	STR_SUN2;
			break;
		case CLASS_NECROMANCER:
			self.netname = 	STR_RAVENSTAFF2;
			break;
		case CLASS_SUCCUBUS:
			self.netname = 	STR_LIGHTNING2;
			break;
		default:	//CLASS_ASSASSIN
			self.netname = 	STR_SET2;
			break;
		}

		other.bluemana += 25;		
		other.greenmana += 25;	

		if (other.items & IT_WEAPON4_1)
		   new (+) IT_WEAPON4;				

	}
	else
		objerror ("weapon_touch: unknown classname");

	sprint (other, STR_YOUGOTTHE);
	sprint (other, self.netname);
	sprint (other, "\n");

	sound (other, CHAN_ITEM, "weapons/weappkup.wav", 1, ATTN_NORM);  // touch sound
	stuffcmd (other, "bf\n");

	max_playermana ();	// Check mana limits

// change to the weapon
	if(other.items&new)
		hadweap=TRUE;

	old = other.items;
	other.items (+) new;
	
	stemp = self;
	self = other;

	max_playermana();

	if(self.attack_finished<time)
	{//So you don't interrupt another selection or firing frame
		self.oldweapon = self.weapon;
		if(!deathmatch||!hadweap)	//In DM, don't switch to new weapon if already had it
			NewBestWeapon (old, new);

		W_SetCurrentWeapon();
	}

	self = stemp;

	if (leave)
		return;

// remove it in single player, or setup for respawning in deathmatch
	self.model = string_null;
	self.solid = SOLID_NOT;
	if (deathmatch == 1)
		self.nextthink = time + 30;
	self.think = SUB_regen;
	
	activator = other;
	SUB_UseTargets();				// fire all targets / killtargets
}


/*
===============================================================================

POWERUPS

===============================================================================
*/

/*
void() powerup_touch;


void() powerup_touch =
{

	if ((other.health <= 0) || (other.classname != "player")||other.model=="models/sheep.mdl")
		return;

	sprint (other, "You got the ");
	sprint (other, self.netname);
	sprint (other,"\n");

	if (deathmatch)
	{
		self.mdl = self.model;
		
		if ((self.classname == "item_artifact_invulnerability") ||
			(self.classname == "item_artifact_invisibility"))
			self.nextthink = time + 60*5;
		else
			self.nextthink = time + 60;
		
		self.think = SUB_regen;
	}	

	sound (other, CHAN_VOICE, self.noise, 1, ATTN_NORM);
	stuffcmd (other, "bf\n");
	self.solid = SOLID_NOT;
	other.items (+) self.items;
	self.model = string_null;

// do the apropriate action	
	if (self.classname == "item_artifact_invulnerability")
	{
		other.invincible_time = 1;
		other.invincible_finished = time + 30;
	}
	
	if (self.classname == "item_artifact_invisibility")
	{
		other.invisible_time = 1;
		other.invisible_finished = time + 30;
	}

	activator = other;
	SUB_UseTargets();				// fire all targets / killtargets
};
*/

void ihealth_touch(void)
{

	if ((other.classname!="player") || (other.health < 1)||other.model=="models/sheep.mdl")
		return;

	if (other.health < other.max_health)
	{
		sound (other, CHAN_VOICE, "items/itempkup.wav", 1, ATTN_NORM);
		other.health += 10;

		if (other.health > other.max_health)
			other.health = other.max_health;

		self.model = string_null;
		self.solid = SOLID_NOT;
		if (deathmatch == 1)
			self.nextthink = time + RESPAWN_TIME;
		self.think = SUB_regen;

		sprint(other, STR_YOUHAVETHE);
		sprint(other,self.netname);
		sprint(other,"\n");

		activator = other;
		SUB_UseTargets();				// fire all targets / killtargets
	}
	if(other.flags2&FL2_POISONED)
	{
		other.flags2(-)FL2_POISONED;
		centerprint(other,"The poison has been cleansed from your blood...\n");
	}
}


void spawn_instant_health(void)
{
	self.touch = ihealth_touch;
	setmodel (self, "models/i_hboost.mdl");
	setsize (self, '0 0 0', '0 0 0');
	self.hull=HULL_POINT;
	self.classname = "item_health";
	self.netname = STR_INSTANTHEALTH;
	StartItem ();
}

/*QUAKED item_health (0 .5 .8) (-8 -8 -45) (8 8 20) FLOATING
Player is given 10 health instantly
-------------------------FIELDS-------------------------

--------------------------------------------------------
*/
void item_health (void)
{
	spawn_instant_health();
}

void mana_touch(void)
{
	if ((other.classname!="player") || (other.health < 1)||other.model=="models/sheep.mdl")
		return;

	if (self.owner == other && self.artifact_ignore_owner_time > time)
		return;
	if (self.artifact_ignore_time > time) 
		return;

	if ((self.classname == "item_mana_green") && (other.greenmana >= other.max_mana))
		return;

	if ((self.classname == "item_mana_blue") && (other.bluemana >= other.max_mana))
		return;

	if ((self.classname == "item_mana_both") && (other.bluemana >= other.max_mana) && (other.greenmana >= other.max_mana))
		return;

	sprint(other, STR_YOUHAVETHE);
	sprint(other,self.netname);
	sprint(other,"\n");

	sound (other, CHAN_VOICE, "items/itempkup.wav", 1, ATTN_NORM);
	stuffcmd (other, "bf\n");

	if (self.classname == "item_mana_green")
		other.greenmana += self.count;
	else if (self.classname == "item_mana_blue")
		other.bluemana += self.count;
	else 
	{
		other.greenmana += self.count;
		other.bluemana += self.count;
	}

	max_playermana();

	self.model = string_null;
	self.solid = SOLID_NOT;
	self.think = SUB_regen;

	activator = other;
	SUB_UseTargets();				// fire all targets / killtargets
	if (!self.owner && deathmatch == 1||world.target=="sheep")
		self.nextthink = time + RESPAWN_TIME;
	else
		remove(self);	//test this!
}

void spawn_item_mana_green(float amount)
{
	setmodel (self, "models/i_gmana.mdl");
	self.touch = mana_touch;
	setsize (self, '0 0 0', '0 0 0');
	self.hull=HULL_POINT;
	self.classname = "item_mana_green";
	self.netname = STR_GREENMANA;
	self.count=amount;
	StartItem ();
}

/*QUAKED item_mana_green (0 .5 .8) (-8 -8 -45) (8 8 20) FLOATING BIG
Player is given 15 green mana instantly
BIG = 30 mana.
-------------------------FIELDS-------------------------
none
--------------------------------------------------------
*/
void item_mana_green (void)
{
	if(self.spawnflags&2)
	{
		self.drawflags(+)SCALE_ORIGIN_CENTER|MLS_POWERMODE;
		self.scale=2;
		spawn_item_mana_green(30);
	}
	else
		spawn_item_mana_green(15);
}


void spawn_item_mana_blue(float amount)
{
	self.touch = mana_touch;
	setmodel (self, "models/i_bmana.mdl");
	setsize (self, '0 0 0', '0 0 0');
	self.hull=HULL_POINT;
	self.classname = "item_mana_blue";
	self.count=amount;
	self.netname = STR_BLUEMANA;
	StartItem ();
}

/*QUAKED item_mana_blue (0 .5 .8) (-8 -8 -45) (8 8 20) FLOATING BIG
Player is given 15 blue mana instantly
BIG = 30
-------------------------FIELDS-------------------------

--------------------------------------------------------
*/
void item_mana_blue (void)
{
	if(self.spawnflags&2)
	{
		self.drawflags(+)SCALE_ORIGIN_CENTER|MLS_POWERMODE;
		self.scale=2;
		spawn_item_mana_blue(30);
	}
	else
		spawn_item_mana_blue(15);
}

void spawn_item_mana_both(float amount)
{
	self.touch = mana_touch;
	setmodel (self, "models/i_btmana.mdl");
	setsize (self, '0 0 0', '0 0 0');
	self.hull=HULL_POINT;
	self.classname = "item_mana_both";
	self.count=amount;
	self.netname = STR_COMBINEDMANA;
	StartItem ();
}

/*QUAKED item_mana_both (0 .5 .8) (-8 -8 -45) (8 8 20) FLOATING BIG
Player is given 15 green and 10 blue mana instantly
BIG = 30 each
-------------------------FIELDS-------------------------

--------------------------------------------------------
*/
void item_mana_both (void)
{
	if(self.spawnflags&2)
	{
		self.drawflags(+)SCALE_ORIGIN_CENTER|MLS_POWERMODE;
		self.scale=2;
		spawn_item_mana_both(30);
	}
	else
		spawn_item_mana_both(15);
}



/*
===============================================================================

ARMOR

===============================================================================
*/

void armor_touch(void)
{
	if((other.classname != "player") || (other.health <= 0)||other.model=="models/sheep.mdl")
	{
		return;
	}

	if(self.classname == "item_armor_amulet")
	{
		other.armor_amulet = 20;
	}
	else if(self.classname == "item_armor_bracer")
	{
		other.armor_bracer = 20;
	}
	else if(self.classname == "item_armor_breastplate")
	{
		other.armor_breastplate = 20;
	}
	else if(self.classname == "item_armor_helmet")
	{
		other.armor_helmet = 20;
	}

	self.solid = SOLID_NOT;
	self.model = string_null;
	if(deathmatch == 1)
	{
		self.nextthink = time + RESPAWN_TIME;
	}
	self.think = SUB_regen;

	sprint(other, STR_YOUHAVETHE);
	sprint(other, self.netname);
	sprint(other, "\n");

	sound(other, CHAN_ITEM, "items/armrpkup.wav", 1, ATTN_NORM);
	stuffcmd(other, "bf\n");

	activator = other;
	SUB_UseTargets();
}


void spawn_item_armor_helmet(void)
{
	setmodel (self, "models/i_helmet.mdl");
	setsize (self, '0 0 0', '0 0 0');
	self.hull=HULL_POINT;
	self.touch = armor_touch;
	self.netname = STR_ARMORHELMET;
	self.classname = "item_armor_helmet";	// [2026-11-11] jsH2+ armor_touch gives armor by classname, and a
			// dropped piece (spawn() leaves it empty) handed out nothing

	StartItem ();
}

/*QUAKED item_armor_helmet (0 .5 .8) (-8 -8 -45) (8 8 20) FLOATING
-------------------------FIELDS-------------------------

--------------------------------------------------------
*/
void item_armor_helmet (void)
{
	spawn_item_armor_helmet();
}

void spawn_item_armor_breastplate (void)
{
	setmodel (self, "models/i_bplate.mdl");
	setsize (self, '0 0 0', '0 0 0');
	self.hull=HULL_POINT;
	self.touch = armor_touch;
	self.netname = STR_ARMORBREASTPLATE;
	self.classname = "item_armor_breastplate";

	StartItem ();
}

/*QUAKED item_armor_breastplate (0 .5 .8) (-8 -8 -45) (8 8 20) FLOATING
-------------------------FIELDS-------------------------

--------------------------------------------------------
*/
void item_armor_breastplate (void)
{
	spawn_item_armor_breastplate();
}

void spawn_item_armor_bracer(void)
{
	setmodel (self, "models/i_bracer.mdl");
	setsize (self, '0 0 0', '0 0 0');
	self.hull=HULL_POINT;
	self.touch = armor_touch;
	self.netname = STR_ARMORBRACER;
	self.classname = "item_armor_bracer";

	StartItem ();
}

/*QUAKED item_armor_bracer (0 .5 .8) (-8 -8 -45) (8 8 20) FLOATING
-------------------------FIELDS-------------------------

--------------------------------------------------------
*/
void item_armor_bracer (void)
{
	spawn_item_armor_bracer();
}

void spawn_item_armor_amulet(void)
{
	setmodel (self, "models/i_amulet.mdl");
	setsize (self, '0 0 0', '0 0 0');
	self.hull=HULL_POINT;
	self.touch = armor_touch;
	self.netname = STR_ARMORAMULET;
	self.classname = "item_armor_amulet";

	StartItem ();
}

/*QUAKED item_armor_amulet (0 .5 .8) (-8 -8 -45) (8 8 20) FLOATING
-------------------------FIELDS-------------------------

--------------------------------------------------------
*/
void item_armor_amulet (void)
{
	spawn_item_armor_amulet();
}


/*
===============================================================================

PLAYER BACKPACKS

===============================================================================
*/

//void GetPuzzle2(entity item, entity person, string which);

// [2026-11-12] jsH2+ TRUE if the bag holds anything the player can still take: BackpackTouch's
// gate, with the same limits BackpackTake uses, so a bag left on the ground keeps its contents
// for a teammate who has room.
float BackpackHasRoom (entity bag, entity p)
{
	float	newweapons;

	if (bag.cnt_torch > 0 && p.cnt_torch < MAX_INV) return TRUE;
	if (bag.cnt_h_boost > 0 && p.cnt_h_boost < MAX_INV) return TRUE;
	if (bag.cnt_sh_boost > 0 && p.cnt_sh_boost < MAX_INV) return TRUE;
	if (bag.cnt_mana_boost > 0 && p.cnt_mana_boost < MAX_INV) return TRUE;
	if (bag.cnt_teleport > 0 && p.cnt_teleport < MAX_INV) return TRUE;
	if (bag.cnt_tome > 0 && p.cnt_tome < MAX_INV) return TRUE;
	if (bag.cnt_summon > 0 && p.cnt_summon < MAX_INV) return TRUE;
	if (bag.cnt_flight > 0 && p.cnt_flight < MAX_INV) return TRUE;
	if (bag.cnt_glyph > 0 && p.cnt_glyph < MAX_INV) return TRUE;
	if (bag.cnt_haste > 0 && p.cnt_haste < MAX_INV) return TRUE;
	if (bag.cnt_blast > 0 && p.cnt_blast < MAX_INV) return TRUE;
	if (bag.cnt_polymorph > 0 && p.cnt_polymorph < MAX_INV) return TRUE;
	if (bag.cnt_invisibility > 0 && p.cnt_invisibility < MAX_INV) return TRUE;
	if (bag.cnt_cubeofforce > 0 && p.cnt_cubeofforce < MAX_INV) return TRUE;
	if (bag.cnt_invincibility > 0 && p.cnt_invincibility < MAX_INV) return TRUE;
	if (bag.bluemana > 0 && p.bluemana < p.max_mana) return TRUE;
	if (bag.greenmana > 0 && p.greenmana < p.max_mana) return TRUE;
	if (bag.armor_amulet > p.armor_amulet) return TRUE;
	if (bag.armor_bracer > p.armor_bracer) return TRUE;
	if (bag.armor_breastplate > p.armor_breastplate) return TRUE;
	if (bag.armor_helmet > p.armor_helmet) return TRUE;
	newweapons = bag.items - (bag.items & p.items);
	if (newweapons) return TRUE;
	return FALSE;
}

float BagListItems (entity p, entity bag, float width);

// [2026-11-12] jsH2+ One bag item, fld being its field, for BackpackTouch (self the bag, other the
// player): moves what fits to the player, takes it out of the bag and prints it after taken earlier
// items. kind 0 an artifact (up to MAX_INV), 1 mana (up to max_mana), 2 armor (only if better; the
// bag's piece goes whole). one and many are the names for one and for several. Returns the new count.
// Hexenwail: upstream passes the bag item as a field parameter (".float fld").  Our hcc compiles a
// field-typed parameter as a new entity field of that name, so self.fld would read one stray field
// (it also grew the entity, which the field-set gate caught).  The item is passed as its index in
// BagListItems' order instead, and these two read and write the field it names.
float BagField (entity e, float fld)
{
	if (fld == 0) return e.cnt_torch;
	else if (fld == 1) return e.cnt_h_boost;
	else if (fld == 2) return e.cnt_sh_boost;
	else if (fld == 3) return e.cnt_mana_boost;
	else if (fld == 4) return e.cnt_teleport;
	else if (fld == 5) return e.cnt_tome;
	else if (fld == 6) return e.cnt_summon;
	else if (fld == 7) return e.cnt_flight;
	else if (fld == 8) return e.cnt_glyph;
	else if (fld == 9) return e.cnt_haste;
	else if (fld == 10) return e.cnt_blast;
	else if (fld == 11) return e.cnt_polymorph;
	else if (fld == 12) return e.cnt_invisibility;
	else if (fld == 13) return e.cnt_cubeofforce;
	else if (fld == 14) return e.cnt_invincibility;
	else if (fld == 15) return e.bluemana;
	else if (fld == 16) return e.greenmana;
	else if (fld == 17) return e.armor_amulet;
	else if (fld == 18) return e.armor_bracer;
	else if (fld == 19) return e.armor_breastplate;
	else if (fld == 20) return e.armor_helmet;
	return 0;
}

void BagFieldSet (entity e, float fld, float v)
{
	if (fld == 0) e.cnt_torch = v;
	else if (fld == 1) e.cnt_h_boost = v;
	else if (fld == 2) e.cnt_sh_boost = v;
	else if (fld == 3) e.cnt_mana_boost = v;
	else if (fld == 4) e.cnt_teleport = v;
	else if (fld == 5) e.cnt_tome = v;
	else if (fld == 6) e.cnt_summon = v;
	else if (fld == 7) e.cnt_flight = v;
	else if (fld == 8) e.cnt_glyph = v;
	else if (fld == 9) e.cnt_haste = v;
	else if (fld == 10) e.cnt_blast = v;
	else if (fld == 11) e.cnt_polymorph = v;
	else if (fld == 12) e.cnt_invisibility = v;
	else if (fld == 13) e.cnt_cubeofforce = v;
	else if (fld == 14) e.cnt_invincibility = v;
	else if (fld == 15) e.bluemana = v;
	else if (fld == 16) e.greenmana = v;
	else if (fld == 17) e.armor_amulet = v;
	else if (fld == 18) e.armor_bracer = v;
	else if (fld == 19) e.armor_breastplate = v;
	else if (fld == 20) e.armor_helmet = v;
}


float BackpackTake (float fld, string one, string many, float kind, float taken)
{
	float	n, room, bagn, have;

	bagn = BagField (self, fld);
	n = bagn;
	if (n <= 0)
		return taken;
	have = BagField (other, fld);
	if (kind == 2)
	{
		if (n <= have)
			return taken;
		BagFieldSet (other, fld, n);
		BagFieldSet (self, fld, 0);
	}
	else
	{
		if (kind == 0)
			room = MAX_INV - have;
		else
			room = other.max_mana - have;
		if (room <= 0)
			return taken;
		if (n > room)
			n = room;
		if (kind == 1 && n == room)
			BagFieldSet (other, fld, other.max_mana);	// exactly full, not a rounding hair under it
		else
			BagFieldSet (other, fld, have + n);
		BagFieldSet (self, fld, bagn - n);
	}

	if (taken)
		sprint (other, ", ");
	if (kind != 2)
	{
		sprint (other, ftos (n));
		sprint (other, " ");
	}
	if (n > 1 && kind == 0)
		sprint (other, many);
	else
		sprint (other, one);
	return taken + 1;
}

void BackpackTouch(void)
{
	float	old, new;
	float	ItemCount;

	if (other.classname != "player"||other.model=="models/sheep.mdl")
		return;
	if (other.health <= 0)
		return;
	if (self.owner == other && self.artifact_ignore_owner_time > time)
		return;
	if (self.artifact_ignore_time > time)
		return;
	// [2026-11-12] jsH2+ a bag with nothing the player can take stays on the ground, as single
	// mana pickups do. Raven's code took it and printed "You get ...Nothing!", so in coop a player
	// with full mana used up a teammate's dropped pack.
	if (!BackpackHasRoom (self, other))
		return;

	// [2026-11-12] jsH2+ the player takes what fits and the rest stays in the bag, which is removed
	// only once it's empty. Raven's code trimmed the bag to what fitted (max_ammo2), gave that and
	// removed the bag, so whatever didn't fit was lost. Only what was taken is printed; the stale
	// number Raven printed before armor pieces and the Invisibility Sphere plural (which followed
	// the Seals count) are gone with the old per-item code.
	ItemCount = 0;
	sprint (other, "You get ");
	ItemCount = BackpackTake (0, STR_TORCH, "Torches", 0, ItemCount);
	ItemCount = BackpackTake (1, STR_HEALTHBOOST, "Quartz Flasks", 0, ItemCount);
	ItemCount = BackpackTake (2, STR_SUPERHEALTHBOOST, "Mystic Urns", 0, ItemCount);
	ItemCount = BackpackTake (3, STR_MANABOOST, "Kraters of Might", 0, ItemCount);
	ItemCount = BackpackTake (4, STR_TELEPORT, "Chaos Devices", 0, ItemCount);
	ItemCount = BackpackTake (5, STR_TOME, "Tomes of Power", 0, ItemCount);
	ItemCount = BackpackTake (6, STR_SUMMON, "Stones of Summoning", 0, ItemCount);
	ItemCount = BackpackTake (7, STR_RINGFLIGHT, "Rings of Flight", 0, ItemCount);
	ItemCount = BackpackTake (8, STR_GLYPH, "Glyphs Of The Ancients", 0, ItemCount);
	ItemCount = BackpackTake (9, STR_HASTE, STR_HASTE, 0, ItemCount);
	ItemCount = BackpackTake (10, STR_BLAST, "Discs of Repulsion", 0, ItemCount);
	ItemCount = BackpackTake (11, STR_POLYMORPH, "Seals of the Ovinomancer", 0, ItemCount);
	ItemCount = BackpackTake (12, STR_INVISIBILITY, "Invisibility Spheres", 0, ItemCount);
	ItemCount = BackpackTake (13, STR_CUBEOFFORCE, "Force Cubes", 0, ItemCount);
	ItemCount = BackpackTake (14, STR_INVINCIBILITY, "Icons of the Defender", 0, ItemCount);
	ItemCount = BackpackTake (15, STR_BLUEMANA, STR_BLUEMANA, 1, ItemCount);
	ItemCount = BackpackTake (16, STR_GREENMANA, STR_GREENMANA, 1, ItemCount);
	ItemCount = BackpackTake (17, STR_ARMORAMULET, STR_ARMORAMULET, 2, ItemCount);
	ItemCount = BackpackTake (18, STR_ARMORBRACER, STR_ARMORBRACER, 2, ItemCount);
	ItemCount = BackpackTake (19, STR_ARMORBREASTPLATE, STR_ARMORBREASTPLATE, 2, ItemCount);
	ItemCount = BackpackTake (20, STR_ARMORHELMET, STR_ARMORHELMET, 2, ItemCount);

	if (!ItemCount) sprint(other,"...Nothing!");

/*	if (self.puzzle_inv1) GetPuzzle2(self, other, self.puzzle_inv1);
	if (self.puzzle_inv2) GetPuzzle2(self, other, self.puzzle_inv2);
	if (self.puzzle_inv3) GetPuzzle2(self, other, self.puzzle_inv3);
	if (self.puzzle_inv4) GetPuzzle2(self, other, self.puzzle_inv4);
	if (self.puzzle_inv5) GetPuzzle2(self, other, self.puzzle_inv5);
	if (self.puzzle_inv6) GetPuzzle2(self, other, self.puzzle_inv6);
	if (self.puzzle_inv7) GetPuzzle2(self, other, self.puzzle_inv7);
	if (self.puzzle_inv8) GetPuzzle2(self, other, self.puzzle_inv8);
*/

//	if the player was using his best weapon, change up to the new one if better

	new = self.items;
	if (!new)
		new = other.weapon;
	old = other.items;
	other.items (+) new;
	self.items = 0;		// [2026-11-12] jsH2+ a bag left with the rest doesn't give its weapons twice

//	change weapons
	sprint (other, "\n");

//	backpack touch sound
	sound (other, CHAN_ITEM, "weapons/ammopkup.wav", 1, ATTN_NORM);
	stuffcmd (other, "bf\n");

//	remove the backpack once it's empty, change self to the player
	if (!BagListItems (other, self, 0))		// [2026-11-12] jsH2+ was always removed
		remove(self);
	else
	{
		// [2026-11-12] jsH2+ a bag left with the rest waits a second before it gives again, so a
		// player standing on it doesn't get a message, sound and flash for every shot that spends
		// mana; and the bag list shows what's left at the next look
		self.artifact_ignore_time = time + 1;
		other.healtype = 0;
	}
	self = other;

//	change to the weapon
	if (!deathmatch)
		self.weapon = new;
	else
		NewBestWeapon (old, new);

	W_SetCurrentWeapon ();
}

// [2026-11-12] jsH2+ [JSH2 REDESIGN] bag contents, the jsp_baglist option on the jsHexen2 Progs page.
// Aiming at a backpack within reach shows its contents to that player as a centered message:
// the header centered, then one bulleted line per item with the real count, " (full)" on items
// the player couldn't take (BackpackHasRoom's rules). The progs can't join strings, so the text
// is sent as a run of stuffcmd pieces that add up to one "centerprint <text>" console line on the
// client ('@' starts a line). It is an ordinary center message, so the message background option
// applies. State lives in Quake fields Raven's progs already declare and nothing else reads on
// players or bags, so there are no new fields and saves load both ways: on the player,
// scalerate = the next look, healamount = when the list was last sent, healtype = which bag it
// showed, walkframe = until when a progs message holds the list off (set in centerprint(),
// builtin.hc); on a bag, healtype = its id.
// The list arrives as console text, which the client runs after the frame's other messages: a
// progs message sent to the player later in the same frame is drawn first and then replaced.
// Clients on other engines lack the "centerprint" command and print "Unknown command" instead.
// Written to spend few globals: this progs is close to NHCC's 65536 limit.
string jsp_baglist (void)
{
	return "Show Bag Contents|Aim at a backpack to see what's inside. Off: no list.";
}

// One bag item, fld being its field: kind 0 an artifact ("Name xN"), 1 mana ("Name N"), 2 armor
// ("Name"); len is the length of name. With width 0 it returns the larger of w and this line's
// length. Otherwise it sends the line, padded with spaces to width so the item lines line up on the
// left while the client centers each line.
float BagListOne (entity p, entity bag, float fld, string name, float len, float kind, float width, float w)
{
	float	n, full, have;

	n = BagField (bag, fld);
	have = BagField (p, fld);
	if (kind == 2)
		full = (n <= have);
	n = floor (n);
	if (n <= 0)
		return w;
	if (kind == 0)
		full = (have >= MAX_INV);
	else if (kind == 1)
		full = (have >= p.max_mana);

	len += 2;		// the bullet and its space
	if (kind == 0)
		len += 1;	// "x"
	if (kind != 2)
	{
		len += 2;	// a space and the first digit
		if (n >= 10) len += 1;
		if (n >= 100) len += 1;
		if (n >= 1000) len += 1;
	}
	if (full)
		len += 7;
	if (!width)
	{
		if (len > w)
			return len;
		return w;
	}

	// the byte before the space is 0x0F, conchars' small centered square (HCC has no \x escape);
	// \1 draws a full line in the console style (\3, the message style, starts every line)
	// Hexenwail: our hcc (utils/hcc/pr_lex.c) knows only the \n and \" escapes, so upstream's
	// \\1 and \\3 lettering codes are left out and every line prints in the message letters.
	// This text is built only with the jsp_ switch on, which Hexenwail's engine never registers.
	stuffcmd (p, "@ ");
	stuffcmd (p, name);
	if (kind == 0)
		stuffcmd (p, " x");
	else if (kind == 1)
		stuffcmd (p, " ");
	if (kind != 2)
		stuffcmd (p, ftos (n));
	if (full)
		stuffcmd (p, " (full)");
	len = width - len;
	while (len >= 4)
	{
		stuffcmd (p, "    ");
		len -= 4;
	}
	while (len >= 1)
	{
		stuffcmd (p, " ");
		len -= 1;
	}
	return w;
}

// Walks the bag in BackpackTouch's order (spawn_health isn't listed: BackpackTouch doesn't give it).
// With width 0 it returns the widest line; otherwise it sends every line at that width.
float BagListItems (entity p, entity bag, float width)
{
	float	w;

	w = 0;
	w = BagListOne (p, bag, 0, STR_TORCH, 5, 0, width, w);
	w = BagListOne (p, bag, 1, STR_HEALTHBOOST, 12, 0, width, w);
	w = BagListOne (p, bag, 2, STR_SUPERHEALTHBOOST, 10, 0, width, w);
	w = BagListOne (p, bag, 3, STR_MANABOOST, 15, 0, width, w);
	w = BagListOne (p, bag, 4, STR_TELEPORT, 12, 0, width, w);
	w = BagListOne (p, bag, 5, STR_TOME, 13, 0, width, w);
	w = BagListOne (p, bag, 6, STR_SUMMON, 18, 0, width, w);
	w = BagListOne (p, bag, 7, STR_RINGFLIGHT, 14, 0, width, w);
	w = BagListOne (p, bag, 8, STR_GLYPH, 21, 0, width, w);
	w = BagListOne (p, bag, 9, STR_HASTE, 14, 0, width, w);
	w = BagListOne (p, bag, 10, STR_BLAST, 17, 0, width, w);
	w = BagListOne (p, bag, 11, STR_POLYMORPH, 23, 0, width, w);
	w = BagListOne (p, bag, 12, STR_INVISIBILITY, 19, 0, width, w);
	w = BagListOne (p, bag, 13, STR_CUBEOFFORCE, 10, 0, width, w);
	w = BagListOne (p, bag, 14, STR_INVINCIBILITY, 20, 0, width, w);
	w = BagListOne (p, bag, 15, STR_BLUEMANA, 9, 1, width, w);
	w = BagListOne (p, bag, 16, STR_GREENMANA, 10, 1, width, w);
	w = BagListOne (p, bag, 17, STR_ARMORAMULET, 20, 2, width, w);
	w = BagListOne (p, bag, 18, STR_ARMORBRACER, 7, 2, width, w);
	w = BagListOne (p, bag, 19, STR_ARMORBREASTPLATE, 11, 2, width, w);
	w = BagListOne (p, bag, 20, STR_ARMORHELMET, 6, 2, width, w);
	return w;
}

void BagListShow (entity p, entity bag)
{
	entity	e;
	float	w, n;

	w = BagListItems (p, bag, 0);
	if (!w)
		return;		// nothing listed: instant health or weapons only

	stuffcmd (p, "centerprint ");
	// a player number, not the player's name: the name would go into the viewer's console line,
	// where a ';' in it would run as a command. Client edicts are 1..maxclients, so the owner's
	// place in the entity list is its number.
	if (coop && bag.owner.classname == "player")
	{
		e = nextent (world);
		n = 1;
		while (e != bag.owner && n < 32)
		{
			e = nextent (e);
			n += 1;
		}
		stuffcmd (p, "Player ");
		stuffcmd (p, ftos (n));
		stuffcmd (p, "'s Backpack");
	}
	else
		stuffcmd (p, "Backpack");
	BagListItems (p, bag, w);
	stuffcmd (p, "\n");
}

// Called from PlayerPostThink. Looks about five times a second, and sends the list when the aimed
// bag changes and then once a second while the player keeps aiming at it; when they look away the
// list is taken down.
void BagListCheck (void)
{
	entity	e, bag;
	vector	eye, d;
	float	along, best;

	if (self.scalerate > time && self.scalerate <= time + 0.2)
		return;
	self.scalerate = time + 0.2;
	if (!cvar ("jsp_baglist"))
		return;
	if (!(self.flags & FL_CLIENT) || self.health <= 0 || self.model == "models/sheep.mdl")
		return;

	// a bag is a trigger, which traceline passes through: take the nearest bag whose box center
	// (17.5 below its origin) lies within 32 units of the line of sight and in reach, with nothing
	// solid in between. 32 takes in a bag on the floor seen with a level view from about 90 away.
	makevectors (self.v_angle);
	eye = self.origin + self.view_ofs;
	bag = world;
	best = 128;
	e = findradius (eye, 160);
	while (e)
	{
		if (e.touch == BackpackTouch)
		{
			d = e.origin - eye;
			d_z -= 17.5;
			along = d * v_forward;
			if (along > 0 && along < best && d * d - along * along < 1024)
			{
				traceline (eye, eye + d, TRUE, self);
				if (trace_fraction == 1)
				{
					bag = e;
					best = along;
				}
			}
		}
		e = e.chain;
	}

	if (self.walkframe > time && self.walkframe <= time + 3)
	{
		self.healtype = 0;		// a message replaced the list; shown at once on the next aim
		return;
	}
	if (bag == world)
	{
		// the list is still the last message: take it down rather than leave it for scr_centertime.
		// "@" (two empty lines) because a bare "centerprint" has no text and the client can't take that.
		if (self.healtype)
			stuffcmd (self, "centerprint @\n");
		self.healtype = 0;
		return;
	}

	if (!bag.healtype)
		bag.healtype = 1 + floor (random () * 1000000);
	if (self.healtype == bag.healtype && self.healamount <= time && time < self.healamount + 1)
		return;
	self.healtype = bag.healtype;
	self.healamount = time;
	BagListShow (self, bag);
}

void MonsterDropStuff(void)
{

	if(!self.flags&FL_MONSTER)
		return;

	if (self.monsterclass < CLASS_GRUNT)
		return;

	DropBackpack();
}

/*
===============
RandomMonsterGoodies

Rolls the random monster drop.  Writes into 'item', the entity DropBackpack is
about to throw -- NOT into self.  Raven wrote these assignments against self,
the corpse, but DropBackpack copies the corpse inventory into 'item' before it
calls this, and nothing copies again afterwards, so every rolled item landed on
a dead body that was about to be discarded and the drop went out empty.  That
is the whole of the "Bad backpack!" report: the roll succeeds, 'total' says one
item, and the dispatch chain below finds every field on 'item' zero.

The return value counts only what DropBackpack's own 'total' counts -- artifacts
and armor.  Mana and instant health travel in their own fields and are tested
separately by the caller, so counting them here routes an instant-item roll into
the single-artifact branch and it falls through.  Raven's probability tables are
untouched.  (uhexen2-9gdx)
===============
*/
float RandomMonsterGoodies (entity item)
{
float chance;
float it_total;

	// HexenC locals are not zero-initialized -- they live in the globals
	// block and keep whatever the last caller left there.  Raven never set
	// this, so a stale nonzero value made the function claim an artifact it
	// had not rolled, which lands the caller in the same 'Bad backpack!'
	// dead end this whole fix is about.  (uhexen2-9gdx)
	it_total = 0;

	// Grunts drop only instant items
	if (self.monsterclass == CLASS_GRUNT)
	{
		if (random() < .15) // %15 chance he'll drop something
		{
			chance = random();
			if (chance < .25)
				item.greenmana = 10;
			else if (chance < .50)
				item.bluemana = 10;
			else if (chance < .75)
			{
				item.greenmana = 10;
				item.bluemana = 10;
			}
			else
			{
				item.spawn_health = 1;
			}
			// Instant items are not artifacts -- see the header comment.
			if (!item.bluemana && !item.greenmana && !item.spawn_health)
				it_total+=1;
		}
	}

	// Henchmen drop instant items or lesser artifacts
	else if (self.monsterclass == CLASS_HENCHMAN)
	{
		if (random() < .15) // %15 chance he'll drop something
		{
			chance = random();

			if (chance < .08)
				item.greenmana = 10;
			else if (chance < .16)
				item.bluemana = 10;
			else if (chance < .24)
			{
				item.greenmana = 10;
				item.bluemana = 10;
			}
			else if (chance < .32)
			{
				item.spawn_health = 1;
			}
			else if (chance < .40)
				item.cnt_torch = 1;
			else if (chance < .48)
				item.cnt_h_boost = 1;
			else if (chance < .56)
				item.cnt_mana_boost = 1;
			else if (chance < .64)
				item.cnt_teleport = 1;
			else if (chance < .72)
				item.cnt_tome = 1;
			else if (chance < .80)
				item.cnt_haste = 1;
			// uhexen2-h77u: this was "else if (chance < .90)", which left
			// [0.90,1.0) setting no field at all -- the henchman passed the
			// 15% drop gate and then dropped nothing, silently.  The grunt and
			// leader chains in this same function both terminate in a bare
			// else, and the leader's absorbs an oversized remainder (0.15
			// against 0.05 steps) rather than rescaling, so a bare else here
			// is Raven's own convention applied to the one chain that missed
			// it.  See gamecode/README.
			else
				item.cnt_blast = 1;
			// Instant items are not artifacts -- see the header comment.
			if (!item.bluemana && !item.greenmana && !item.spawn_health)
				it_total+=1;
		}
	}
	// Leaders drop armor or artifacts
	else if (self.monsterclass == CLASS_LEADER)
	{
		if (random() < .15) // %15 chance he'll drop something
		{
			chance = random();

			 if (chance < .05)
				item.cnt_torch = 1;
			else if (chance < .10)
				item.cnt_h_boost = 1;
			else if (chance < .15)
				item.cnt_sh_boost = 1;
			else if (chance < .20)
				item.cnt_mana_boost = 1;
			else if (chance < .25&&!(world.spawnflags&MISSIONPACK))
				item.cnt_teleport = 1;
			else if (chance < .30)
				item.cnt_tome = 1;
			else if (chance < .35)
				item.cnt_summon = 1;
			else if (chance < .40)
				item.cnt_invisibility = 1;
			else if (chance < .45)
				item.cnt_glyph = 1;
			else if (chance < .50)
				item.cnt_haste = 1;
			else if (chance < .55)
				item.cnt_blast = 1;
			else if (chance < .60)
				item.cnt_polymorph = 1;
			else if (chance < .65)
				item.cnt_cubeofforce = 1;
			else if (chance < .70)
				item.cnt_invincibility = 1;
			else if (chance < .75)
				item.armor_amulet = 20;
			else if (chance < .80)
				item.armor_bracer = 20;
			else if (chance < .85)
				item.armor_breastplate = 20;
			else
				item.armor_helmet = 20;
			// Leaders roll no instant items, but keep the same guard so the
			// accounting stays correct if the table ever grows one.
			if (!item.bluemana && !item.greenmana && !item.spawn_health)
				it_total+=1;
		}
	}
	return it_total;
}

// [2026-11-11] jsH2+ [JSH2 REDESIGN] loose drops, the jsp_loosedrops option on the jsHexen2 Progs page.
// Anything that is not a player drops its contents as separate pickups instead
// of one bag, and a monster flings them out the way Quake throws its backpack. Other
// engines don't register the cvar, read 0, and keep the vanilla drop.
float LOOSE_MANA_BOTH	= 100;	// kinds past the ARTIFACT_* range (1-15)
float LOOSE_MANA_BLUE	= 101;
float LOOSE_MANA_GREEN	= 102;
float LOOSE_HEALTH		= 103;
float LOOSE_AMULET		= 104;
float LOOSE_BRACER		= 105;
float LOOSE_BREASTPLATE	= 106;
float LOOSE_HELMET		= 107;
float LOOSE_MAX			= 8;	// more items than this and the drop stays one bag (see DropBackpack)

// [2026-11-11] jsH2+ [JSH2 REDESIGN] never called: the engine lists the option only when the loaded progs defines this.
void jsp_loosedrops (void)
{
}

void LooseDropOne (float kind, float amount, float i, float a0)
{
entity it, oself;
float a, s;

	it = spawn();
	setorigin(it, self.origin + '0 0 40');
	it.flags = FL_ITEM;
	it.solid = SOLID_TRIGGER;	// StartItem (owner set) makes it PUSHPULL and keeps this velocity
	it.owner = self;
	it.artifact_ignore_time = time + 0.1;

	// golden-angle steps (137.5 degrees; Hexen II cos/sin take degrees) keep every
	// heading well apart without knowing the count.
	// Breakables and item_spawner keep the vanilla straight pop (spawner prizes sit on
	// pedestals); from the second item on, Raven's commented-out 20 u/s spread.
	a = a0 + i * 137.5;
	s = 20 * (i > 0);
	it.velocity_z = 200;
	if (self.flags & FL_MONSTER)
	{
		s = random(80,120);
		it.velocity_z = 300;
	}
	it.velocity_x = cos(a) * s;	// component math: vector temporaries cost three globals each
	it.velocity_y = sin(a) * s;

	oself = self;
	self = it;
	if (kind < LOOSE_MANA_BOTH)
		spawn_artifact(kind, NO_RESPAWN);
	else if (kind == LOOSE_MANA_BOTH)
		spawn_item_mana_both(amount);
	else if (kind == LOOSE_MANA_BLUE)
		spawn_item_mana_blue(amount);
	else if (kind == LOOSE_MANA_GREEN)
		spawn_item_mana_green(amount);
	else if (kind == LOOSE_HEALTH)
		spawn_instant_health();
	else if (kind == LOOSE_AMULET)
		spawn_item_armor_amulet();
	else if (kind == LOOSE_BRACER)
		spawn_item_armor_bracer();
	else if (kind == LOOSE_BREASTPLATE)
		spawn_item_armor_breastplate();
	else
		spawn_item_armor_helmet();
	self = oself;
}

float LooseDropRun (float kind, float n, float amount, float i, float a0)
{
	while (n > 0)
	{
		LooseDropOne(kind, amount, i, a0);
		i += 1;
		n -= 1;
	}
	return i;
}

void DropLooseItems (entity holder)
{
float i, a0;

	a0 = random(360);
	i = LooseDropRun(ARTIFACT_TORCH, holder.cnt_torch, 0, 0, a0);
	i = LooseDropRun(ARTIFACT_HP_BOOST, holder.cnt_h_boost, 0, i, a0);
	i = LooseDropRun(ARTIFACT_SUPER_HP_BOOST, holder.cnt_sh_boost, 0, i, a0);
	i = LooseDropRun(ARTIFACT_MANA_BOOST, holder.cnt_mana_boost, 0, i, a0);
	i = LooseDropRun(ARTIFACT_TELEPORT, holder.cnt_teleport, 0, i, a0);
	i = LooseDropRun(ARTIFACT_TOME, holder.cnt_tome, 0, i, a0);
	i = LooseDropRun(ARTIFACT_SUMMON, holder.cnt_summon, 0, i, a0);
	i = LooseDropRun(ARTIFACT_INVISIBILITY, holder.cnt_invisibility, 0, i, a0);
	i = LooseDropRun(ARTIFACT_GLYPH, holder.cnt_glyph, 0, i, a0);
	i = LooseDropRun(ARTIFACT_HASTE, holder.cnt_haste, 0, i, a0);
	i = LooseDropRun(ARTIFACT_BLAST, holder.cnt_blast, 0, i, a0);
	i = LooseDropRun(ARTIFACT_POLYMORPH, holder.cnt_polymorph, 0, i, a0);
	i = LooseDropRun(ARTIFACT_FLIGHT, holder.cnt_flight, 0, i, a0);
	i = LooseDropRun(ARTIFACT_CUBEOFFORCE, holder.cnt_cubeofforce, 0, i, a0);
	i = LooseDropRun(ARTIFACT_INVINCIBILITY, holder.cnt_invincibility, 0, i, a0);

	// one each from here; equal blue and green (every random roll) is the existing
	// combined-mana pickup
	if (holder.bluemana && (holder.bluemana == holder.greenmana))
	{
		LooseDropOne(LOOSE_MANA_BOTH, holder.bluemana, i, a0);
		i += 1;
	}
	else
	{
		if (holder.bluemana)
		{
			LooseDropOne(LOOSE_MANA_BLUE, holder.bluemana, i, a0);
			i += 1;
		}
		if (holder.greenmana)
		{
			LooseDropOne(LOOSE_MANA_GREEN, holder.greenmana, i, a0);
			i += 1;
		}
	}
	if (holder.spawn_health)
	{
		LooseDropOne(LOOSE_HEALTH, 0, i, a0);
		i += 1;
	}
	if (holder.armor_amulet)
	{
		LooseDropOne(LOOSE_AMULET, 0, i, a0);
		i += 1;
	}
	if (holder.armor_bracer)
	{
		LooseDropOne(LOOSE_BRACER, 0, i, a0);
		i += 1;
	}
	if (holder.armor_breastplate)
	{
		LooseDropOne(LOOSE_BREASTPLATE, 0, i, a0);
		i += 1;
	}
	if (holder.armor_helmet)
		LooseDropOne(LOOSE_HELMET, 0, i, a0);
}

/*
===============
BadBackpackDump

Diagnostic for the "Bad backpack!" case: DropBackpack decided a single item
was being dropped, then walked its whole if/else dispatch chain without any
branch matching.  The accumulated field set and the dispatched field set are
identical, so a fallthrough means a value-level mismatch -- 'total' summed to
1 while every individual field read as false.  Dump 'total' and every nonzero
field so a repro under "developer 1" pins down which one.  (uhexen2-hwky)
===============
*/
void BadBackpackDump(entity bag, float total)
{
	dprint(" total=");
	dprint(ftos(total));
	if (bag.cnt_torch)		{ dprint(" torch=");		dprint(ftos(bag.cnt_torch)); }
	if (bag.cnt_h_boost)		{ dprint(" h_boost=");		dprint(ftos(bag.cnt_h_boost)); }
	if (bag.cnt_sh_boost)		{ dprint(" sh_boost=");		dprint(ftos(bag.cnt_sh_boost)); }
	if (bag.cnt_mana_boost)		{ dprint(" mana_boost=");	dprint(ftos(bag.cnt_mana_boost)); }
	if (bag.cnt_teleport)		{ dprint(" teleport=");		dprint(ftos(bag.cnt_teleport)); }
	if (bag.cnt_tome)		{ dprint(" tome=");		dprint(ftos(bag.cnt_tome)); }
	if (bag.cnt_summon)		{ dprint(" summon=");		dprint(ftos(bag.cnt_summon)); }
	if (bag.cnt_invisibility)	{ dprint(" invisibility=");	dprint(ftos(bag.cnt_invisibility)); }
	if (bag.cnt_glyph)		{ dprint(" glyph=");		dprint(ftos(bag.cnt_glyph)); }
	if (bag.cnt_haste)		{ dprint(" haste=");		dprint(ftos(bag.cnt_haste)); }
	if (bag.cnt_blast)		{ dprint(" blast=");		dprint(ftos(bag.cnt_blast)); }
	if (bag.cnt_polymorph)		{ dprint(" polymorph=");	dprint(ftos(bag.cnt_polymorph)); }
	if (bag.cnt_flight)		{ dprint(" flight=");		dprint(ftos(bag.cnt_flight)); }
	if (bag.cnt_cubeofforce)	{ dprint(" cubeofforce=");	dprint(ftos(bag.cnt_cubeofforce)); }
	if (bag.cnt_invincibility)	{ dprint(" invincibility=");	dprint(ftos(bag.cnt_invincibility)); }
	if (bag.armor_amulet)		{ dprint(" amulet=");		dprint(ftos(bag.armor_amulet)); }
	if (bag.armor_bracer)		{ dprint(" bracer=");		dprint(ftos(bag.armor_bracer)); }
	if (bag.armor_breastplate)	{ dprint(" breastplate=");	dprint(ftos(bag.armor_breastplate)); }
	if (bag.armor_helmet)		{ dprint(" helmet=");		dprint(ftos(bag.armor_helmet)); }
	if (bag.bluemana)		{ dprint(" bluemana=");		dprint(ftos(bag.bluemana)); }
	if (bag.greenmana)		{ dprint(" greenmana=");	dprint(ftos(bag.greenmana)); }
	if (bag.spawn_health)		{ dprint(" spawn_health=");	dprint(ftos(bag.spawn_health)); }
	dprint("\n");
}

/*
===============
DropBackpack
===============
*/
void DropBackpack(void)
{
entity item,old_self;
float total, loose;

	item = spawn();

	if(self.playerclass==CLASS_CRUSADER)
		self.cnt_glyph=rint(self.cnt_glyph/5);
	total = 0;

	if (self.cnt_torch > 3)
		total += item.cnt_torch = 3;
	else
		total += item.cnt_torch = self.cnt_torch;

	if (self.cnt_h_boost > 3)
		total += item.cnt_h_boost = 3;
	else
		total += item.cnt_h_boost = self.cnt_h_boost;

	if (self.cnt_sh_boost > 3)
		total += item.cnt_sh_boost = 3;
	else
		total += item.cnt_sh_boost = self.cnt_sh_boost;

	if (self.cnt_mana_boost > 3)
		total += item.cnt_mana_boost = 3;
	else
		total += item.cnt_mana_boost = self.cnt_mana_boost;

	if (self.cnt_teleport > 3)
		total += item.cnt_teleport = 3;
	else
		total += item.cnt_teleport = self.cnt_teleport;

	if (self.cnt_tome > 3)
		total += item.cnt_tome = 3;
	else
		total += item.cnt_tome = self.cnt_tome;

	if (self.cnt_summon > 3)
		total += item.cnt_summon = 3;
	else
		total += item.cnt_summon = self.cnt_summon;

	if (self.cnt_invisibility > 3)
		total += item.cnt_invisibility = 3;
	else
		total += item.cnt_invisibility = self.cnt_invisibility;

	if (self.cnt_glyph > 3)
		total += item.cnt_glyph = 3;
	else
		total += item.cnt_glyph = self.cnt_glyph;

	if (self.cnt_haste > 3)
		total += item.cnt_haste = 3;
	else
		total += item.cnt_haste = self.cnt_haste;

	if (self.cnt_blast > 3)
		total += item.cnt_blast = 3;
	else
		total += item.cnt_blast = self.cnt_blast;

	if (self.cnt_polymorph > 3)
		total += item.cnt_polymorph = 3;
	else
		total += item.cnt_polymorph = self.cnt_polymorph;

	if (self.cnt_flight > 3)
		total += item.cnt_flight = 3;
	else
		total += item.cnt_flight = self.cnt_flight;

	if (self.cnt_cubeofforce > 3)
		total += item.cnt_cubeofforce = 3;
	else
		total += item.cnt_cubeofforce = self.cnt_cubeofforce;

	if (self.cnt_invincibility > 3)
		total += item.cnt_invincibility = 3;
	else
		total += item.cnt_invincibility = self.cnt_invincibility;

	// Full armor on this body?
	if (self.armor_amulet==20)
	{
		total += 1;
		item.armor_amulet = self.armor_amulet;
	}

	if (self.armor_bracer==20)
	{
		total += 1;
		item.armor_bracer = self.armor_bracer;
	}

	if (self.armor_breastplate==20)
	{
		total += 1;
		item.armor_breastplate = self.armor_breastplate;
	}

	if (self.armor_helmet==20)
	{
		total += 1;
		item.armor_helmet = self.armor_helmet;
	}

	// Any mana or instant health 	
	item.bluemana = self.bluemana;
	item.greenmana = self.greenmana;
	item.spawn_health = self.spawn_health;


	if (!total && !item.bluemana && !item.greenmana && !item.spawn_health) 
		if(self.classname!="player")
			total=RandomMonsterGoodies(item);	// rolls into the drop, not the corpse

	if (!total && !item.bluemana && !item.greenmana && !item.spawn_health) 
	{	// Nothing to put in the backpack
		remove(item);
		return;
	}

	setorigin(item,self.origin);
	item.origin = self.origin + '0 0 40';
	item.flags(+)FL_ITEM;
	item.solid = SOLID_TRIGGER;
	item.movetype = MOVETYPE_TOSS;
	item.owner = self;
	item.artifact_ignore_owner_time = time + 2;
	item.artifact_ignore_time = time + 0.1;

	// [2026-11-11] jsH2+ [JSH2 REDESIGN] loose drops; a player's pack stays a bag, and so does a drop of more
	// than LOOSE_MAX items (only custom maps carry that many) so it can't flood the map.
	// total counts artifacts and armor; mana and health add up to three more.
	loose = (self.classname != "player") && cvar("jsp_loosedrops");
	if (loose)
		loose = (total + (item.bluemana > 0) + (item.greenmana > 0) + (item.spawn_health > 0) <= LOOSE_MAX);
	if (loose)
	{
		DropLooseItems(item);
		remove(item);
	}
	else if ((total == 1 && !item.bluemana && !item.greenmana && !item.spawn_health) ||
	    (total == 0 &&  item.bluemana && !item.greenmana && !item.spawn_health)  ||
		(total == 0 && !item.bluemana &&  item.greenmana && !item.spawn_health)  ||
	    (total == 0 && !item.bluemana && !item.greenmana &&  item.spawn_health))
	{	// throw out the individual item
		item.velocity_z = 200;
//		item.velocity_x = random(-20,20);
//		item.velocity_y = random(-20,20);

		old_self = self;
		self = item;

		if (item.cnt_torch)
		{
			spawn_artifact(ARTIFACT_TORCH,NO_RESPAWN);
		}
		else if (item.cnt_h_boost)
		{
			spawn_artifact(ARTIFACT_HP_BOOST,NO_RESPAWN);
		}
		else if (item.cnt_sh_boost)
		{
			spawn_artifact(ARTIFACT_SUPER_HP_BOOST,NO_RESPAWN);
		}
		else if (item.cnt_mana_boost)
		{
			spawn_artifact(ARTIFACT_MANA_BOOST,NO_RESPAWN);
		}
		else if (item.cnt_teleport)
		{
			spawn_artifact(ARTIFACT_TELEPORT,NO_RESPAWN);
		}
		else if (item.cnt_tome)
		{
			spawn_artifact(ARTIFACT_TOME,NO_RESPAWN);
		}
		else if (item.cnt_summon)
		{
			spawn_artifact (ARTIFACT_SUMMON,NO_RESPAWN);
		}
		else if (item.cnt_invisibility)
		{
			spawn_artifact (ARTIFACT_INVISIBILITY,NO_RESPAWN);
		}
		else if (item.cnt_glyph)
		{
			spawn_artifact (ARTIFACT_GLYPH,NO_RESPAWN);
		}
		else if (item.cnt_haste)
		{
			spawn_artifact (ARTIFACT_HASTE,NO_RESPAWN);
		}
		else if (item.cnt_blast)
		{
			spawn_artifact(ARTIFACT_BLAST,NO_RESPAWN);
		}
		else if (item.cnt_polymorph)
		{
			spawn_artifact (ARTIFACT_POLYMORPH,NO_RESPAWN);
		}
		else if (item.cnt_flight)
		{
			spawn_artifact (ARTIFACT_FLIGHT,NO_RESPAWN);
		}
		else if (item.cnt_cubeofforce)
		{
			spawn_artifact (ARTIFACT_CUBEOFFORCE,NO_RESPAWN);
		}
		else if (item.cnt_invincibility)
		{
			spawn_artifact (ARTIFACT_INVINCIBILITY,NO_RESPAWN);
		}
		//this could never happen
		/*else if ((item.bluemana) && (item.greenmana))
		{
			spawn_item_mana_both(self.bluemana);
		}
		*/
		//these items could respawn in dmatch!
		else if (item.bluemana)
		{
			spawn_item_mana_blue(self.bluemana);
		}
		else if (item.greenmana)
		{
			spawn_item_mana_green(self.greenmana);
		}
		else if (item.spawn_health)
		{
			spawn_instant_health();
		}
		else if (item.armor_amulet)
		{
			spawn_item_armor_amulet();
		}
		else if (item.armor_bracer)
		{
			spawn_item_armor_bracer();
		}
		else if (item.armor_breastplate)
		{
			spawn_item_armor_breastplate();
		}
		else if (item.armor_helmet)
		{
			spawn_item_armor_helmet();
		}
		else
		{
			dprint("Bad backpack! From entity: ");
			dprint(old_self.classname);
			dprint(" at ");
			dprint(vtos(old_self.origin));
			BadBackpackDump(item, total);
			self = old_self;

			// Do NOT remove(item) here.  A misclassified drop used to
			// destroy the loot outright, which is a real gameplay loss,
			// not just a debug message.  Fall back to a normal backpack
			// so nothing is lost while the root cause is still unknown.
			// (uhexen2-hwky)
			item.velocity_z = 300;
			setmodel (item, "models/bag.mdl");
			setsize (item, '-16 -16 -45', '16 16 10');
			item.hull = HULL_POINT;
			item.touch = BackpackTouch;
			item.nextthink = time + 120;	// remove after 2 minutes
			item.think = SUB_Remove;
			return;
		}
		self = old_self;
	}
	else
	{
		item.velocity_z = 300;
//		item.velocity_x = random(-20,20);
//		item.velocity_y = random(-20,20);

		setmodel (item, "models/bag.mdl");
		setsize (item, '-16 -16 -45', '16 16 10');
		item.hull=HULL_POINT;
		item.touch = BackpackTouch;
	
		item.nextthink = time + 120;	// remove after 2 minutes
		item.think = SUB_Remove;

		// Do NOT remove(item) on !total here.  bluemana, greenmana and
		// spawn_health are copied to the item after `total` is accumulated,
		// so they never count toward it -- a mana/health-only drop reaches
		// this branch with total==0 and must survive.  The genuine
		// nothing-to-drop case already returned at the early-out above.
		// (uhexen2-9r3n)
	}

	self.cnt_torch=0;
    self.cnt_h_boost=0;
    self.cnt_sh_boost=0;
    self.cnt_mana_boost=0;
    self.cnt_teleport=0;
    self.cnt_tome=0;
    self.cnt_summon=0;
    self.cnt_invisibility=0;
    self.cnt_glyph=0;
    self.cnt_haste=0;
    self.cnt_blast=0;
    self.cnt_polymorph=0;
    self.cnt_flight=0;
    self.cnt_cubeofforce=0;
    self.cnt_invincibility=0;

	self.armor_amulet=0;
	self.armor_bracer=0;
	self.armor_breastplate = 0;
	self.armor_helmet = 0;
	self.bluemana=0;
	self.greenmana=0;
	self.spawn_health=0;
}

