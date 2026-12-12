/*
==============================================================================

Q:\art\models\monsters\FISH\FISH1.hc

==============================================================================
*/

// For building the model
$cd Q:\art\models\monsters\FISH
$origin 0 0 0
$base BASE SKIN
$skin SKIN
$skin SKIN2
$flags 0

//
$frame SWIM01       SWIM02       SWIM03       SWIM04       SWIM05       
$frame SWIM06       SWIM07       SWIM08       SWIM09       SWIM10       
$frame SWIM11       SWIM12       SWIM13       SWIM14       SWIM15       
$frame SWIM16       SWIM17       SWIM18       SWIM19       SWIM20       
$frame SWIM21       SWIM22       SWIM23       SWIM24       SWIM25       
$frame SWIM26       SWIM27       SWIM28       SWIM29       SWIM30       
$frame SWIM31       SWIM32       SWIM33       SWIM34       SWIM35       
$frame SWIM36       SWIM37       SWIM38       SWIM39       SWIM40       




// Frame Code
float FISH_STAGE_MOVE = 1;
float FISH_STAGE_FOLLOW = 2;
float FISH_STAGE_BORED = 3;

void fish_hover(void);
void fish_move(void);


float fish_friends(void)
{
	entity item,test;
	float bad, steps;

	item = findradius(self.origin, 100);
	while (item)
	{
		if (item.classname == "monster_fish" && item != self)
		{
			// Hexenwail (#762): the walk looks for self up item's chain of
			// leaders, so it follows only live fish.  Any other entity's
			// goalentity is its own business (two monsters fighting each
			// other point at each other), and following it could loop until
			// the runaway limit, a Host_Error.  The chain ends at the first
			// entity that is not a fish with a model, the leader test from
			// fish_follow.  The step cap is a second guard against a cycle of
			// fish, which a reused slot could make: a chain of 64 fish is
			// refused as if it led to self.  Real schools are a few fish.
			test = item.goalentity;
			bad = FALSE;
			steps = 0;
			while(test != world && bad != TRUE)
			{
				if (test == self)
					bad = TRUE;
				else if (test.classname != "monster_fish" || !test.modelindex)
					test = world;
				else
				{
					steps += 1;
					if (steps >= 64)
						bad = TRUE;
					else
						test = test.goalentity;
				}
			}
			if (!bad)
			{
				self.goalentity = item;
				self.goalentity.fish_leader_count += 1;
				return TRUE;
			}
		}
		item = item.chain;
	}

	return FALSE;
}

void fish_follow(void)
{
	float leader_ok;
	entity hop;

	thinktime self : HX_FRAME_TIME;

	AdvanceFrame($SWIM01,$SWIM40);

	if (self.goalentity == world)	/* experienced by Rugxulo */
	{
		self.think = fish_hover;
		self.monster_stage = FISH_STAGE_MOVE;
		return;
	}

	if (random() > 0.1)
		return;

	// Hexenwail (#759): every write below goes through goalentity, and a
	// freed leader's slot can be reused by any entity half a second later.
	// fish_leader_count shares its .union slot with the player's
	// camera_time (entity.hc), so the leader, and the leader's leader
	// before we follow it, must still be fish before anything is written
	// through them.  The test is the one #758 added; see the orphan
	// branch below.  The parentheses matter: hcc binds "=" (priority 5)
	// tighter than "&&" (6), so without them this is (leader_ok = a == b) && c.
	leader_ok = (self.goalentity.classname == "monster_fish" && self.goalentity.modelindex);

	if (random() < .05)
	{
		self.monster_duration = random(250,450);
		self.monster_stage = FISH_STAGE_BORED;
		self.think = fish_hover;
		if (leader_ok)
			self.goalentity.fish_leader_count -= 1;
		self.goalentity = world;
		//dprint("Fish got bored\n");
		//self.drawflags (-) MLS_ABSLIGHT;
		return;	/* a return was missing here -- O.S. */
	}

	self.movedir = self.monster_last_seen - self.origin + randomv('-20 -20 -25', '20 20 25');
	if (leader_ok)
	{
		hop = self.goalentity.goalentity;
		if (hop.classname == "monster_fish" && hop.modelindex)
		{
			self.goalentity.fish_leader_count -= 1;
			self.goalentity = hop;
			self.goalentity.fish_leader_count += 1;
		}
	}

	if (!leader_ok)
	{	// [2026-06-12] jsH2+ (HoT/uhexen2): a dead or removed school
		// leader read as the map origin - the whole school swam to
		// '0 0 0'. An orphaned fish just keeps its last heading.
		// Hexenwail: fish never carry FL_ALIVE (monster_fish sets no
		// flags2), so upstream's "!(flags2 & FL_ALIVE)" test orphaned
		// every follower, and the next bored roll then wrote
		// fish_leader_count on world ("assignment to world entity").
		// A dead fish is removed at once (fish_die), and a freed or
		// reused slot fails one of these two tests. Back to the move
		// stage, so it looks for a new leader instead of following world.
		// No fish_leader_count -= 1 here: the leader failed the test, so
		// the slot is no longer the fish we counted on, and the write would
		// land on whatever owns it now (#759).
		self.goalentity = world;
		self.monster_stage = FISH_STAGE_MOVE;
	}
	else
		self.monster_last_seen = self.goalentity.origin;

	self.count = 80 + random(20);
	self.movedir_x /= self.count;
	self.movedir_y /= self.count;
	self.movedir_z /= self.count;
	self.fish_speed = vhlen(self.movedir);

	self.think = fish_move;
}

void fish_move(void)
{
	float retval;

	thinktime self : HX_FRAME_TIME;

	AdvanceFrame($SWIM01,$SWIM40);

	self.ideal_yaw = vectoyaw(self.movedir);
	ChangeYaw();
	retval = walkmove(self.angles_y, self.fish_speed, FALSE);
	retval = movestep(0, 0, self.movedir_z, FALSE);
	/*
	if (retval != 2)
	{
		self.goalentity = world;
		self.monster_stage = FISH_STAGE_MOVE;
	}
	*/
	if (self.count >= 170)
		self.fish_speed *= 1.05;
	else if (self.count < 30)
		self.fish_speed *= .9;

	self.count -= 1;
	if (self.count < 1)
	{
		self.count = 0;
		if (self.monster_stage == FISH_STAGE_MOVE)
		{
			if (fish_friends())
			{
				self.monster_stage = FISH_STAGE_FOLLOW;
				self.think = fish_follow;
				self.monster_last_seen = self.goalentity.origin;
				//self.drawflags (+) MLS_ABSLIGHT;
				//self.abslight = 0;
				//self.goalentity.drawflags (+) MLS_ABSLIGHT;
				//self.goalentity.abslight = 2.5;
				//dprint("Following!\n");
			}
			else
				self.think = fish_hover;
		}
		else if (self.monster_stage == FISH_STAGE_FOLLOW)
			self.think = fish_follow;
		else if (self.monster_stage == FISH_STAGE_BORED)
			self.think = fish_hover;
	}
}

void fish_hover(void)
{
	float try;

	thinktime self : HX_FRAME_TIME;

	AdvanceFrame($SWIM01,$SWIM40);

	if (self.monster_stage == FISH_STAGE_BORED)
	{
		self.monster_duration -= 1;
		if (self.monster_duration <= 0)
			self.monster_stage = FISH_STAGE_MOVE;
	}

	if (random() < 0.02)
	{
		try = 0;
		while (try < 10)
		{
			self.movedir = randomv('-100 -100 -30', '100 100 30');
			tracearea(self.origin, self.origin + self.movedir, self.mins, self.maxs, FALSE, self);
			if (trace_fraction == 1)
			{
				self.think = fish_move;

				self.count = 170 + random(30);
				self.movedir_x /= 400;
				self.movedir_y /= 400;
				self.movedir_z /= 400;
				self.fish_speed = vhlen(self.movedir);
				try = 999;
			}
			try += 1;
		}
	}
}

void fish_die(void)
{
	remove(self);
}

/*QUAKED monster_fish (1 0 0) (-16 -16 -8) (16 16 8) 
Ambient Fish

-------------------------FIELDS-------------------------
skin:  0 = bright colored, 1 = darker colored
--------------------------------------------------------

*/
void monster_fish(void)
{
	precache_model2 ("models/fish.mdl");

	self.takedamage = DAMAGE_YES;
	self.solid = SOLID_SLIDEBOX;
	self.movetype = MOVETYPE_FLY;
	self.flags (+) FL_SWIM | FL_MONSTER;
	self.yaw_speed = 2;
	self.hull = HULL_PLAYER;
	self.monster_stage = FISH_STAGE_MOVE;
	self.mass = 99999; // Big fishies!

//	self.drawflags (+) MLS_POWERMODE;

	setmodel (self, "models/fish.mdl");
	self.skin = 0;

	setsize (self, '-10 -10 -8', '10 10 8');
	self.health = 1;

	self.th_die = fish_die;
	self.think = fish_hover;
	thinktime self : HX_FRAME_TIME;
}

