/*
==============================================================================

Q:\art\models\weapons\meteor\final\meteor.hc

==============================================================================
*/
// For building the model
$cd Q:\art\models\weapons\meteor\final
$origin 0 0 0
$base BASE skin
$skin skin
$flags 0

//
$frame idle

//
$frame Select1      Select2      Select3      Select4      Select5      
$frame Select6      Select7      Select8      Select9      Select10     
$frame Select11     Select12     Select13     Select14     Select15     
$frame Select16     Select17     Select18     

//
$frame fire1     fire2     fire3     fire4     fire5     
$frame fire6     fire7     fire8     fire9     


void MeteoriteFizzle (void)
{
	CreateWhiteSmoke(self.origin,'0 0 8',HX_FRAME_TIME * 2);
	remove(self);
}

void MeteorThink (void)
{
float sky;
	sky = pointcontents(self.origin) == CONTENT_SKY;
	if(self.lifetime<time)
	{
		if(sky)
			remove(self);
		else if(self.dmg==3)
			MeteoriteFizzle();
		else
			MultiExplode();
		return;
	}

	if(self.dmg>3 && !sky)
		CreateWhiteSmoke(self.origin,'0 0 8',HX_FRAME_TIME * 2);

	self.think=MeteorThink;
	thinktime self : 0.3;
}

void MeteorTouch (void)
{
	// Keep the original flight/bounce timer; a meteor still in sky at expiry vanishes.
	if (pointcontents(self.origin) == CONTENT_SKY)
		return;

	if(other.controller==self.owner)
		return;

	if(self.dmg==3)
	{
		if(other==world)
		{
			if(!self.pain_finished&&random()<0.3)
			{
				sound(self.controller,CHAN_BODY,"misc/rubble.wav",1,ATTN_NORM);
				self.pain_finished=TRUE;
			}
			return;
		}
		else if(other.classname=="meteor")
			return;
	}

	if(other.takedamage&&other.health)
	{
		T_Damage(other,self,self.owner,self.dmg);
		if(self.dmg>3)
		{
			if((other.flags&FL_CLIENT||other.flags&FL_MONSTER)&&other.mass<200)
			{
			vector hitdir;
				hitdir=self.o_angle*300;
				hitdir_z+=150;
				if(hitdir_z<0)
					hitdir_z=0;
				other.velocity=hitdir;
				other.flags(-)FL_ONGROUND;
			}
			self.dmg/=2;
		}
	}
	else if(self.dmg>3)
		self.dmg=100;

	if(self.dmg>3)
		MultiExplode();
	else
		MeteoriteFizzle();
}

void FireMeteor (string type)
{
vector org;
entity meteor;
	meteor=spawn();
	setmodel(meteor,"models/tempmetr.mdl");
	if(type=="minimeteor")
	{
		meteor.classname="minimeteor";
		meteor.velocity=RandomVector('200 200 0');
		meteor.velocity_z=random(200,400);
		meteor.lifetime=time + 1.5;
		meteor.dmg=3;
		meteor.scale=random(0.15,0.45);
		meteor.movetype=MOVETYPE_BOUNCE;
		org=self.origin;
		setsize(meteor,'0 0 0', '0 0 0');
	}
	else
	{
		meteor.th_die=MultiExplode;
		if(self.classname=="player")
		{
			self.greenmana-=8;
			self.velocity+=normalize(v_forward)*-300;//include mass
			self.flags(-)FL_ONGROUND;
		}
		meteor.classname="meteor";
		self.punchangle_x = -6;
		sound(self,CHAN_AUTO,"crusader/metfire.wav",1,ATTN_NORM);
		self.attack_finished=time + 0.7;
		self.effects(+)EF_MUZZLEFLASH;
		makevectors(self.v_angle);
		meteor.speed=1000;
		meteor.o_angle=normalize(v_forward);		
		meteor.velocity=meteor.o_angle*meteor.speed;
		meteor.veer=30;
		meteor.lifetime=time + 5;
		meteor.dmg=75;
		meteor.movetype=MOVETYPE_FLYMISSILE;
		traceline(self.origin,self.origin+self.proj_ofs+v_forward*12,TRUE,self);
		org=trace_endpos;
		setsize(meteor,'0 0 0', '0 0 0');
	}
//	meteor.abslight = 0.5;
	// Pa3PyX
//	meteor.drawflags(+)MLS_FIREFLICKER;//|MLS_ABSLIGHT;
	meteor.abslight = 1.0;
	meteor.drawflags (+) (MLS_FIREFLICKER | MLS_ABSLIGHT);

	meteor.avelocity=RandomVector('360 360 360');

	if(self.classname=="tornato")
		meteor.owner=self.controller;
	else if(self.classname=="meteor")
		meteor.owner=self.owner;
	else
		meteor.owner=self;
	meteor.controller=self;

	meteor.solid=SOLID_BBOX;
	meteor.touch=MeteorTouch;

	meteor.think=MeteorThink;
	thinktime meteor : 0.1;

	setorigin(meteor,org);
}

// [2026-12-17] Komi - [JSH2 REDESIGN] Keep incidental damage independent of the tornado's choice of prey.
string jsp_tornado (void)
{
	return "Smart Tornado Targeting|Tornadoes seek living targets first, then movable objects. Off restores classic targeting, including scenery.";
}

float tornado_priority (entity storm, entity prey)
{
	if (!prey || prey == storm.enemy || prey == storm.owner || prey.owner == storm.owner)
		return 0;
	if (!prey.takedamage || prey.health <= 0 || !prey.solid || (prey.effects & EF_NODRAW))
		return 0;
	if (prey.classname == "buddha_shield" || prey.classname == "buddha_firewalker")
		return 0;
	if (teamplay && prey.classname == "player" && (coop || storm.controller.team == prey.team))
		return 0;
	if (prey.mass >= 500*storm.scale)
		return 0;
	if (prey.flags2 & FL_ALIVE)
		return 2;
	if (!prey.movetype || prey.movetype == MOVETYPE_PUSH || prey.solid == SOLID_BSP)
		return 0;
	return 1;
}

// [2026-12-17] Komi - Check passenger clearance before every lift or carry, including the final move before release.
float tornado_place (entity victim, vector carrypos)
{
vector top;
	top=victim.maxs;
	// [2026-12-17] Komi - A ducking archer keeps the player hull even though tracearea chooses a hull from the box alone.
	if (victim.hull == HULL_PLAYER && victim.size_z < 56)
		top_z=victim.mins_z+56;
	// A coarse clip hull can omit a thin wall. Check the passenger's
	// path in the point hull as well as sweeping its full bounds.
	traceline(victim.origin,carrypos,TRUE,victim);
	if (trace_startsolid || trace_allsolid || trace_fraction < 1)
		return FALSE;
	tracearea(victim.origin,carrypos,victim.mins,top,FALSE,victim);
	if (trace_startsolid || trace_allsolid || trace_fraction < 1)
		return FALSE;
	setorigin(victim,carrypos);
	return TRUE;
}

void tornado_release (entity storm, float grace, float thrown_or_escaped)
{
entity victim;
	victim=storm.enemy;
	storm.enemy=world;
	storm.movechain.movechain=world;
	storm.movechain.chainmoved=SUB_Null;
	if (victim != world && victim.movetype == MOVETYPE_NONE && victim.oldmovetype != MOVETYPE_NONE)
	{
		victim.movetype=victim.oldmovetype;
		victim.flags(-)FL_ONGROUND;
		// [2026-12-17] Komi - Let a passenger clear the funnel before contact or suction can bring it back.
		if (grace > 0)
			victim.upside_down=time+grace;
		// [2026-12-17] Komi - A fading or merging funnel must leave the shared charge and Blast timer alone.
		if (thrown_or_escaped)
			victim.safe_time=time+grace;
	}
}

// [2026-12-17] Komi - A removed passenger's slot can be reused before the tornado thinks again.
float tornado_holding (entity storm, vector center)
{
entity victim;
vector offset;
	victim=storm.enemy;
	if (!victim)
		return FALSE;
	if (victim.movetype != MOVETYPE_NONE || !victim.oldmovetype || !victim.solid || victim.health <= 0)
	{
		tornado_release(storm,0,FALSE);
		return FALSE;
	}

	// [2026-12-17] Komi - Portal mistook the funnel's own lift for an escape and canceled Hexen II's timed hold.
	offset=victim.origin-center;
	if ((victim.flags2 & FL_TORNATO_SAFE) ||
		offset_x < storm.mins_x || offset_x > storm.maxs_x ||
		offset_y < storm.mins_y || offset_y > storm.maxs_y ||
		offset_z < storm.mins_z || offset_z > storm.maxs_z)
	{
		victim.flags2(-)FL_TORNATO_SAFE;
		tornado_release(storm,10,TRUE);
		return FALSE;
	}
	return TRUE;
}

// [2026-12-17] Komi - Only the funnel can ride the unchecked engine movechain through a gap too small for its passenger.
void tornado_carry (void)
{
entity victim;
	// [2026-12-17] Komi - The funnel has already moved, so compare the passenger with its previous position.
	if (!tornado_holding(self.owner,self.init_org))
		return;
	victim=self.owner.enemy;
	if (!tornado_place(victim,victim.origin + (self.origin - self.init_org)))
	{
		tornado_release(self.owner,10,TRUE);
		return;
	}
	self.init_org=self.origin;
}

// [2026-12-17] Komi - Older saves can still have a passenger linked directly to the funnel.
void tornado_attach (entity funnel)
{
	funnel.movechain=world;
	funnel.init_org=funnel.origin;
	funnel.chainmoved=tornado_carry;
}

void tornado_check_passenger (entity storm)
{
	if (tornado_holding(storm,storm.origin))
		if (storm.movechain.movechain)
			tornado_attach(storm.movechain);
}

// [2026-12-17] Komi - A restored tornado may move before its first think, so convert the old passenger link before physics.
void tornado_restore_passengers (void)
{
entity storm;
	storm=find(world,classname,"tornato");
	while (storm)
	{
		if (storm.movechain != world && storm.movechain.movechain != world)
			tornado_check_passenger(storm);
		storm=find(storm,classname,"tornato");
	}
}

void() tornato_die = [++24 .. 47]
{
	tornado_check_passenger(self);
	if(cycle_wrapped)
	{
		if(self.enemy)
		{
			self.enemy.avelocity='0 500 0';
			tornado_release(self,3,FALSE);
		}
		if(self.movechain!=world)
			remove(self.movechain);
		remove(self);
		return;
	}
	self.movechain.frame+=1;
	if(self.movechain.frame>24)
		self.movechain.frame=0;
	if(self.movechain.scale>0.04)
		self.movechain.scale-=0.04;
	if(self.movechain.avelocity_y>0)
		self.movechain.avelocity_y-=20;
};

void() tornato_spin = [++0 .. 23]
{
float distance,content;
float pick_up, spread, smart, priority, bestpriority;

	tornado_check_passenger(self);
	smart=cvar("jsp_tornado");
	if (smart && self.goalentity != world)
	{
		if (!tornado_priority(self,self.goalentity))
			self.goalentity=world;
		else if (!visible(self.goalentity))
			self.goalentity=world;
	}

	if(time>self.lifetime||self.torncount<self.owner.torncount - 1)
	{
		self.movechain.drawflags(+)MLS_ABSLIGHT|SCALE_ORIGIN_BOTTOM|SCALE_TYPE_XYONLY;
		self.think=tornato_die;
		thinktime self : 0;
	}
	self.movechain.frame+=1;
	if(self.movechain.frame>24)
		self.movechain.frame=0;

//FIXME:  add tracking to movement and firing.
	if(random()<0.2)
	{
		self.velocity_x+=random(-100*self.scale,100*self.scale);
		if(fabs(self.velocity_x)>1000)
			self.velocity_x/=2;
	}
	
	if(random()<0.2)
	{
		self.velocity_y+=random(-100*self.scale,100*self.scale);
		if(fabs(self.velocity_y)>1000)
			self.velocity_y/=2;
	}

	content=pointcontents(self.origin);
	if(content==CONTENT_WATER||content==CONTENT_LAVA)
	{
		self.velocity_z+=random(33,200);
		// [2026-11-12] jsH2+ the spread goes through a local: HCC passed the last
		// argument's random() in its place
		spread=random(20);
		particle4(self.origin,spread,264*15,PARTICLETYPE_GRAV,random()*10);
		spread=random(20);
		particle4(self.origin,spread,random(406,414),PARTICLETYPE_GRAV,random(10));
	}
	else if(random()<0.2)
	{
		distance=random(-30,15);//tries to stay on ground
		if(self.goalentity!=world&&self.enemy!=self.goalentity)
			if(self.goalentity.origin_z>self.origin_z)//unless goal is above it
				distance=random(-30,30);
		self.velocity_z+=distance;
		if(fabs(self.velocity_z)>333)
			self.velocity_z/=3;
	}

	if(self.enemy!=world)
	{
	vector org, dir;
	float let_go;
		self.velocity=self.velocity*0.5;
		org=self.origin;
		if(self.enemy.size_z<self.size_z)
			org_z+=random(10)*self.scale+4*self.scale;

		self.enemy.velocity='0 0 0';
		let_go=!tornado_place(self.enemy,org);
		self.movechain.init_org=self.movechain.origin;
//FIXME:  throw the Sheep
		if(!let_go&&self.enemy!=world&&!self.enemy.flags2&FL_ALIVE)//Don't let go of it if it's not a creature
			if(random()>=0.4||self.goalentity==world||(!visible(self.goalentity))||self.goalentity.health<=0)
				self.pain_finished=time+1;
			else
			{
				self.pain_finished=-1;
				if(self.goalentity.solid==SOLID_BSP&&self.goalentity.origin=='0 0 0')
					dir=normalize((self.goalentity.absmax+self.goalentity.absmin)*0.5-self.enemy.origin);
				else
					dir=normalize(self.goalentity.origin-self.enemy.origin);
			}
		if(!let_go&&self.enemy.takedamage&&self.enemy.health>0&&self.pain_finished>time)
		{
			if(random()<0.3)
				T_Damage(self.enemy,self,self.owner,self.scale);//was 3*is this needed with meteors flying out?
		}
		else
		{
			if(!let_go)
				if(self.pain_finished==-1)		//Throw it at my goal!
					self.enemy.velocity=dir*350*self.scale;
				else
				{
					self.enemy.velocity_z=random(200*self.scale);
					self.enemy.velocity_x=random(200*self.scale,-200*self.scale);
					self.enemy.velocity_y=random(200*self.scale,-200*self.scale);
				}
			self.pain_finished=time;
			if(self.enemy.flags2&FL_ALIVE)
			{
				if(self.enemy.classname=="player_sheep")
				{
					sound(self.enemy,CHAN_VOICE,"misc/sheepfly.wav",1,ATTN_NORM);
					self.enemy.pain_finished=time+1;
				}
			}
			if(!let_go)
				self.enemy.avelocity_y=random(200*self.scale);
			tornado_release(self,3+let_go*7,TRUE);
		}
		if(self.enemy.classname=="player")
		{
			self.enemy.punchangle_y=random(3,12);//FIXME: Do WRITEBYTE on angles?
			self.enemy.punchangle_x=random(-3,3);//FIXME: Do WRITEBYTE on angles?
			self.enemy.punchangle_z=random(-3,3);//FIXME: Do WRITEBYTE on angles?
		}
		if(self.enemy!=world&&self.goalentity==self.enemy)
			self.goalentity=world;//Hunt a new target, if it can
	}
	if(random()<0.3)
	{
	entity sucker;
	float seekspeed;
		sucker=findradius(self.origin,500);
		while(sucker)
		{
			pick_up=TRUE;
			if(sucker.monsterclass>=CLASS_BOSS)
				if(sucker.flags&FL_MONSTER||sucker.classname=="buddha_shield"||sucker.classname=="buddha_firewalker")
					pick_up=FALSE;
			if(!sucker.solid||sucker.solid==SOLID_BSP||sucker.upside_down>=time)
				pick_up=FALSE;
			if(teamplay&&sucker.classname=="player"&&(coop||self.controller.team==sucker.team))
				pick_up=FALSE;
			if(pick_up&&sucker.takedamage&&sucker.health>0&&sucker!=self.enemy&&sucker.mass<500*self.scale&&visible(sucker)&&sucker!=self.owner&&sucker.owner!=self.owner)
				if(sucker.movetype&&sucker.movetype!=MOVETYPE_PUSH)
				{
					seekspeed=(500 - vlen(sucker.origin-self.origin));
					sucker.velocity=normalize(self.origin-sucker.origin)*seekspeed;
					if(sucker.velocity_z<30)
						sucker.velocity_z=30;
					sucker.flags(-)FL_ONGROUND;
					if(sucker.classname=="player")
						sucker.adjust_velocity=sucker.velocity;
				}
			sucker=sucker.chain;
		}
		if (smart && tornado_priority(self,self.goalentity) < 2)
		{
		float closest;
			bestpriority=0;
			closest=1001;
			self.goalentity=world;
			sucker=findradius(self.origin,1000);
			while (sucker)
			{
				priority=tornado_priority(self,sucker);
				if (priority && priority >= bestpriority)
				{
					distance=vlen(sucker.origin-self.origin);
					if (priority > bestpriority || distance < closest)
						if (visible(sucker))
						{
							self.goalentity=sucker;
							bestpriority=priority;
							closest=distance;
						}
				}
				sucker=sucker.chain;
			}
		}
		if(self.goalentity!=world&&visible(self.goalentity)&&self.goalentity.health>0)
		{
				seekspeed = random(150,333);
				if(self.goalentity.solid==SOLID_BSP&&self.goalentity.origin=='0 0 0')
					distance=vlen((self.goalentity.absmax+self.goalentity.absmin)*0.5-self.origin);
				else
					distance=vlen(self.goalentity.origin-self.origin);//Swoop in when close!
				if(distance<256)
					seekspeed+=(256-distance);
				// [2026-11-14] jsH2+ whole vector: Raven's HCC tested only x, so a target falling straight down added no catch-up speed
				if(self.goalentity.velocity != '0 0 0')
					seekspeed+=vlen(self.goalentity.velocity);
				self.velocity=(self.velocity*3+normalize(self.goalentity.origin-self.origin)*seekspeed*self.scale)*0.25;//too fast?
		}
		else if (smart)
			self.goalentity=world;
		else
		{
		float bestdist;
			self.goalentity=world;//out of sight, out of mind
			bestdist=1001;
			sucker=findradius(self.origin,1000);
			while(sucker)
			{
				pick_up=TRUE;
				if(sucker.classname=="buddha_shield"||sucker.classname=="buddha_firewalker")
					pick_up=FALSE;
				if(!sucker.solid)
					pick_up=FALSE;
				if(teamplay&&sucker.classname=="player"&&(coop||self.controller.team==sucker.team))
					pick_up=FALSE;
				if(sucker.takedamage&&sucker.health&&sucker!=self.enemy&&sucker.mass<500*self.scale&&visible(sucker)&&sucker!=self.owner&&!sucker.effects&EF_NODRAW&&pick_up&&sucker.owner!=self.owner)
				{
					if(sucker.solid==SOLID_BSP&&sucker.origin=='0 0 0')
						distance=vlen((sucker.absmax+sucker.absmin)*0.5-self.origin);
					else
						distance=vlen(sucker.origin-self.origin);

					if(self.goalentity.velocity=='0 0 0')
					{
						if(sucker.velocity!='0 0 0'&&(sucker.flags2&FL_ALIVE))
						{
							bestdist=distance;
							self.goalentity=sucker;
						}
						else if(!self.goalentity.flags2&FL_ALIVE)
						{
							if(sucker.flags2&FL_ALIVE)
							{
								bestdist=distance;
								self.goalentity=sucker;
							}
							else if(distance<bestdist)
							{
								bestdist=distance;
								self.goalentity=sucker;
							}
						}
						else if(sucker.flags2&FL_ALIVE&&distance<bestdist)
						{
							bestdist=distance;
							self.goalentity=sucker;
						}
					}
					else if(distance<bestdist&&sucker.velocity!='0 0 0'&&(sucker.flags2&FL_ALIVE))
					{
						bestdist=distance;
						self.goalentity=sucker;
					}
				}
				sucker=sucker.chain;
			}
		}
 	}

	if(random()<0.1)
	{
		if(random()<0.1)
		{
			self.proj_ofs_z=random(6,54);
			self.v_angle_x=random(-30,30);
			self.v_angle_y=random(-360,360);
			FireMeteor("meteor");
		}
		else
			FireMeteor("minimeteor");
	}
	if(self.flags&FL_ONGROUND)
	{
	vector dir;
		self.velocity_z*=-0.333;//Maybe a little more bounce?
		self.flags(-)FL_ONGROUND;
		dir_z=random(20,70);
		distance=random(10,30);
		SpawnPuff (self.origin, dir,distance,self);
		CreateWhiteSmoke(self.origin,'0 0 8',HX_FRAME_TIME * 2);
	}
	if(self.t_width<time)
	{
		sound(self,CHAN_VOICE,"crusader/tornado.wav",1,ATTN_NORM);
		self.t_width=time+1;
	}
};

void()funnal_touch;
void tornato_merge (void)
{
//FIXME:  Don't scale up rocks- just add more rocks?
	self.scale+=0.025;
	self.owner.scale+=0.025;
	self.goalentity.scale-=0.024;
	self.goalentity.owner.scale-=0.024;
	if(self.scale>=self.target_scale)
	{
		self.touch=funnal_touch;
		self.scale=self.owner.scale=self.target_scale;
		self.think=SUB_Null;
		self.nextthink=-1;
		if (self.goalentity.owner.enemy)
			tornado_release(self.goalentity.owner,3,FALSE);
		remove(self.goalentity.owner);
		remove(self.goalentity);
	}
	else
	{
		self.think=tornato_merge;
		thinktime self : 0.01;
	}
}

void funnal_touch (void)
{
//FIXME:  Ignore the controlling player's projectiles, leaving it in to test
	if(other != world && other != self.owner)
		if(!storm_reaches(other))
			return;
	if(other.monsterclass>=CLASS_BOSS&&(other.flags&FL_MONSTER||other.classname=="buddha_shield"||other.classname=="buddha_firewalker"))
	{
		T_Damage(other,self,self.owner,7);
		traceline((self.absmin+self.absmax)*0.5,(other.absmin+other.absmax)*0.5,FALSE,self);
		SpawnPuff(trace_endpos,randomv('-1 -1 -1','1 1 1'),5,other);
		return;
	}

	if(other==self.controller||other.controller==self.owner||other==world||other==self.owner||other==self.owner||other.classname=="tornato"||(other.classname=="funnal"&&other.aflag)||other.movetype==MOVETYPE_PUSH)
		return;

	if(teamplay&&other.classname=="player"&&(coop||self.controller.team==other.team))
		return;

	if(self.aflag)
	{
		if (self.owner.enemy)
			tornado_release(self.owner,3,FALSE);
		self.owner.think=SUB_Remove;
		self.think=SUB_Remove;
		return;
	}

	if(other.classname=="funnal"&&other.scale>=1&&self.scale>=1&&other.scale+self.scale<2.5)
	{
//Add random to stall the merging
		tracearea(self.origin,self.origin,self.mins+other.mins,self.maxs+other.maxs,TRUE,self);
		if(trace_startsolid || trace_allsolid || trace_fraction<1)
			return;
		self.goalentity=other;
		self.touch=other.touch=SUB_Null;
		if(other.controller!=self.controller)
			self.owner.owner=self.owner.controller=self.controller=self.owner;
//make scaling gradual
		self.drawflags=MLS_ABSLIGHT|SCALE_ORIGIN_BOTTOM;
		self.owner.drawflags=SCALE_ORIGIN_BOTTOM;
		other.drawflags=MLS_ABSLIGHT+SCALE_ORIGIN_BOTTOM+SCALE_TYPE_XYONLY;
		self.target_scale=self.scale+other.scale;
		if(self.target_scale>2.5)
			self.target_scale=2.5;
		setsize(self,self.mins+other.mins,self.maxs+other.maxs);
		// Grow only the trigger; changing mins offsets the flying player hull.
		tornato_merge();
	}
	else if(other!=self.owner.enemy&&other.movetype&&other.mass<500*self.scale&&other.classname!="funnal")//Can't pick up or move extremely heavy objects, bounce off them?
	{
		// [2026-12-17] jsH2+ Touching the funnel during a throw must not extend the recapture delay.
		if(other.upside_down>=time)
			return;

		// [2026-12-17] Komi - A dying monster can still touch the funnel with negative health on every tick.
		if(other.takedamage&&other.health<=0)
			return;
		if(other.takedamage&&other.solid!=SOLID_BSP)
		{
			if(!other.touch)
				other.touch=obj_push;//Experimental
			if(self.owner.enemy==world && other.safe_time<time)
			if(tornado_place(other,self.origin+'0 0 4'))
			{		
				tornado_attach(self);
				other.flags(-)FL_ONGROUND;
				other.velocity='0 0 0';
				if(other.flags2&FL_ALIVE)
					other.avelocity='0 0 0';
				else
				{
					other.avelocity_x=random(360);
					other.avelocity_z=random(360);
				}
				other.oldmovetype=other.movetype;
				other.movetype=MOVETYPE_NONE;
				self.owner.enemy=other;
				self.owner.pain_finished=time+random(3,10);//How long to hold them before throwing them away
				if(other.classname=="player_sheep"&&other.flags2&FL_ALIVE)
				{
					sound(other,CHAN_VOICE,"misc/sheepfly.wav",1,ATTN_NORM);
					other.pain_finished=time+1;
				}
				return;
			}
		}
		vector dir;
		float last_contact;
		// [2026-12-17] jsH2+ Require a gap between shoves, as for impact damage.
		// A funnel can touch the same body twice per tick or briefly miss a resting one.
		last_contact=other.upside_down;
		other.upside_down=time;
		if(last_contact+0.3>time)
			return;

		dir=normalize(self.angles);
		dir*=random(200,700)*self.scale;
		// [2026-12-17] jsH2+ Only add a shove to momentum the target still has.
		if(resting_step_monster(other))
			other.velocity=dir;
		else
			other.velocity+=dir;
		other.velocity_z=random(100,250)*self.scale;
		other.flags(-)FL_ONGROUND;
		if(other.takedamage)
			T_Damage(other,self.owner,self.owner.controller,5*self.scale);
		if(other.classname=="player_sheep"&&other.flags2&FL_ALIVE)
		{
			sound(other,CHAN_VOICE,"misc/sheepfly.wav",1,ATTN_NORM);
			other.pain_finished=time+1;
		}
	}
}

void() tornato_grow = [++48 .. 72]
{
	tornado_check_passenger(self);
	if(cycle_wrapped)
	{
		self.movechain.scale=1;
		self.think=tornato_spin;
		thinktime self : 0;
	}
	self.movechain.frame+=1;
	if(self.movechain.frame>24)
		self.movechain.frame=0;
	self.movechain.scale+=0.04;
};
 
void FireMeteorTornado (void)
{
/*
FIX:
1:	BUG:If pull someone out of water & they die, stay in swim mode.(Fly mode does this with water too)
2:	More particles & splash sound when hit water
3:  Deflect projectiles
4:  Limit 2, if 3rd made, erase 1st
5:  Shorten life?
6:  Can't hurt owner
9:	Player's view should actually be changed with WRITEBYTE's?
10: Screw up aim of people inside tornado
11: gradual suck in, then stick to center?
12: incorporate mass?  At least check to see if it can be picked up, maybe give a little resistance
13: Meteors are going through walls
14:	Change bounding box to match what it picked up?
15: Scale up to match something big it picked up?
16: Check it there's room in front to make it, and at what height, use v_forward if possible.  If not enough room:?
17: Auntie Em, Auntie Em!
18:	Don't even consider movetype_push's?
19:	Scale randomly?
20:	Origins MUST be at bottom
21: Particle and Puff Sprites at origin when onground
22: If pick up something not alive, throw it at goalentity?  Random chance?
23: Bounding box should be a little bigger
24: If it hits water while holding a player, it should go down and drown them.
*/
entity tornato,funnal;
vector org;

	// Sweep the same foot-anchored player hull that will fly the tornado.
	makevectors(self.v_angle);
	org=self.origin+normalize(v_forward)*16;
	org_z=self.origin_z+1;
	tracearea(self.origin,org,'-16 -16 0','16 16 56',TRUE,self);
	if(trace_startsolid || trace_allsolid)
		return;
	org=trace_endpos;

	self.greenmana-=20;
	sound(self,CHAN_WEAPON,"crusader/torngo.wav",1,ATTN_NORM);
		
	tornato=spawn();
	self.torncount+=1;
	tornato.torncount=self.torncount;
	tornato.solid=SOLID_NOT;
	tornato.movetype=MOVETYPE_FLY;
	tornato.owner=tornato.controller=self;
	tornato.classname="tornato";
	tornato.enemy=world;
	setmodel(tornato,"models/tornato.mdl");
	setsize(tornato,'-16 -16 0','16 16 56');
	tornato.hull=HULL_PLAYER;
	setorigin(tornato,org);
	tornato.velocity=normalize(v_forward)*250+'0 0 20';
	tornato.velocity_z=0;
	tornato.scale=1;
	if(visible(self.enemy)&&self.enemy.flags2&FL_ALIVE)//Infront too?
		if (!cvar("jsp_tornado") || tornado_priority(tornato,self.enemy))
			tornato.goalentity=self.enemy;
	tornato.lifetime=time + 20;
	tornato.think=tornato_grow;
	thinktime tornato : 0;

	funnal=spawn();
	funnal.owner=tornato;
	funnal.solid=SOLID_TRIGGER;
	funnal.classname="funnal";
	funnal.movetype=MOVETYPE_FLYMISSILE;
	funnal.drawflags(+)MLS_ABSLIGHT|SCALE_ORIGIN_BOTTOM|SCALE_TYPE_ZONLY;
	funnal.abslight=0.2;
	funnal.scale=0.01;
	tornato.movechain=funnal;
	funnal.avelocity='0 100 0';
	funnal.controller=self;
	funnal.touch=funnal_touch;
	funnal.lifetime=time+1.7;
	setmodel(funnal,"models/funnal.mdl");
	setsize(funnal,'-16 -16 0','16 16 56');
	funnal.hull=HULL_PLAYER;
	setorigin(funnal,org);
}

void()meteor_ready_loop;
void() Cru_Met_Attack;

void meteor_power_fire (void)
{
	// [2026-12-17] Komi - Hold the last recoil pose until the next tornado is due without blocking weapon switches with attack_finished.
	if(self.weaponframe==$fire9 && self.weaponframe_cnt>time+0.001)
		return;

	self.wfs = advanceweaponframe($fire1,$fire9);
	self.th_weapon=meteor_power_fire;
	// [2026-12-17] Komi - Keep the tornado cycle running between shots without flashing the idle pose.
	if(self.wfs==WF_CYCLE_WRAPPED && !(self.button0 && self.greenmana>=20 && (self.artifact_active&ART_TOMEOFPOWER)))
	{
		self.last_attack=time;
		meteor_ready_loop();
	}
	else if(self.weaponframe==$fire1 && self.attack_finished<=time)
	{
		// [2026-12-17] Komi - Keep the original nine-step recovery even when the firing animation plays faster.
		self.weaponframe_cnt=time+9*HX_FRAME_TIME;
		FireMeteorTornado();
	}
}

void meteor_fire (void)
{
	self.wfs = advanceweaponframe($fire1,$fire9);
	self.th_weapon=meteor_fire;

	if((!self.button0||self.attack_finished>time)&&self.wfs==WF_CYCLE_WRAPPED)
	{
		self.last_attack=time;
		meteor_ready_loop();
	}
	else if(self.weaponframe==$fire1 &&self.attack_finished<=time)
			FireMeteor("meteor");
}

void() Cru_Met_Attack =
{
	// [2026-12-17] Komi - A held button can restart the attack during a saved game redraw, before the tornado recovery has elapsed.
	if(self.th_weapon==meteor_power_fire || self.weaponframe_cnt>time)
		return;
	if(self.artifact_active&ART_TOMEOFPOWER)
		self.th_weapon=meteor_power_fire;
	else
		self.th_weapon=meteor_fire;
	thinktime self : 0;
};

void meteor_ready_loop (void)
{
	self.weaponframe_cnt=0;
	self.weaponframe = $idle;
	self.th_weapon=meteor_ready_loop;
}

void meteor_select (void)
{
//go to ready loop, not relaxed?
	self.wfs = advanceweaponframe($Select1,$Select16);
	self.weaponmodel = "models/meteor.mdl";
	self.th_weapon=meteor_select;
	self.last_attack=time;
	// Pa3PyX
//	if(self.wfs==WF_CYCLE_WRAPPED)
	if(self.weaponframe==$Select16)
	{
		self.attack_finished = time - 1;
		meteor_ready_loop();
	}
}

void meteor_deselect (void)
{
	self.weaponframe_cnt=0;
	self.wfs = advanceweaponframe($Select16,$Select1);
	self.th_weapon=meteor_deselect;

	if(self.wfs==WF_CYCLE_WRAPPED)
		W_SetCurrentAmmo();
}

