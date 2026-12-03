# Generates the five greybox hull designs in game/data/ships/*.json.
# The JSON files are what the game reads; edit them by hand or re-run this (python3 tools/gen_ships.py).
# Sizes follow a log ladder, x4 per class: 15 m, 60 m, 250 m, 1 km, 4 km.
# Support hulls (economy, docs/economy.md): harvester, transport and drone.
import json, math, os, re
OUT=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','game','data','ships')+os.sep
HULL=[((.12,.08,.40),(0,0,0)),((.15,.10,.06),(0,0,-.44)),((.04,.05,.08),(0,.13,.05)),((.03,.03,.20),(.17,0,0)),((.03,.03,.20),(-.17,0,0))]
DENS={'reactor':900,'engine':700,'thruster':500,'sensor':300,'gun':600,'uplink':300,'hold':150,'scoop':400,'miner':600,'depot':150,'repair':300,'shield':500,'life_support':300,'jammer':400}
C=[ # id name L cruise accel turn structHP dens shield armour(bow,stern,dorsal,ventral,side) modHP
 ('fighter','Dart',15,300,200,12.0,60,60,2.0,(6,4,4,4,4),30),
 ('corvette','Kestrel',60,180,25,1.5,400,50,1.0,(30,15,20,20,20),120),
 ('frigate','Halberd',250,100,10,0.5,2000,40,0.6,(90,40,60,50,60),500),
 ('cruiser','Bastion',1000,60,3,0.12,9000,30,0.25,(220,70,160,140,160),2200),
 ('capital','Monolith',4000,35,1,0.03,40000,25,0.12,(380,80,280,240,280),9000),
 ('drone','Mule',80,250,20,1.2,300,40,1.0,(15,8,8,8,8),100),
 ('harvester','Gleaner',120,120,6,0.6,1200,40,0.8,(40,20,30,30,30),250),
 ('transport','Barge',300,80,4,0.3,2500,30,0.6,(60,30,40,40,40),400),
 ('tender','Mender',200,100,6,0.5,1600,40,0.7,(50,25,35,35,35),300),
]
SUPPORT=('drone','harvester','transport','tender')
# Weapons (docs/weapons.md). Shield generator: points, regen a second.
SHIELD={'corvette':(300,20),'frigate':(1000,40),'cruiser':(10000,200),'capital':(20000,300)}
# Firing arcs by mount name: the way the mount faces (hull space) and how far off that it bears, deg.
# Side mounts face port and are mirrored. Missiles and EM fire all round and are left out.
ARC={'Cannon':((0,0,1),15),'Dorsal turret':((0,1,0),100),'Ventral turret':((0,-1,0),100),'Wing gun':((.7,0,.7),75),
     'Aft turret':((0,1,0),100),'Ventral aft turret':((0,-1,0),100),'Broadside':((1,0,0),60),'Bow laser':((0,0,1),70),
     'Radiation projector':((0,0,1),60),'Mass driver':((0,0,1),45),'Point defence':((0,-1,0),110),'Dorsal point defence':((0,1,0),110)}
# Ammunition pools: energy, kinetic, missile (arsenal units; each shot costs its weapon's `ammo`).
ARSENAL={'fighter':(0,400,0),'corvette':(40,1500,0),'frigate':(60,600,4),'cruiser':(150,400,16),'capital':(400,800,40)}
# Per weapon kind and hull: damage, penetration mm, rounds/s, muzzle velocity m/s, spread mrad,
# traverse deg/s (0: fixed), range m. Lasers are instant (muzzle velocity is nominal).
WEAPON={
 'cannon':{'fighter':(12,8,6,1500,4,0,3000),'corvette':(40,30,3,2000,2,120,5000),'frigate':(150,90,1,3000,1,40,10000),'cruiser':(600,220,.5,5000,.5,10,20000),'capital':(2000,400,.3,8000,.3,4,35000)},
 'point_defence':{'corvette':(8,10,10,2500,3,180,2500),'frigate':(10,12,12,2500,3,180,3000),'cruiser':(12,15,15,3000,3,180,4000),'capital':(15,15,20,3000,3,180,5000)},
 'railgun':{'cruiser':(900,500,.25,15000,.2,8,30000),'capital':(2500,450,.15,20000,.15,3,35000)},
 'laser':{'corvette':(20,25,1.5,300000,.3,120,6000),'frigate':(60,60,1,300000,.2,40,12000),'cruiser':(200,120,.5,300000,.15,15,25000),'capital':(500,200,.4,300000,.1,6,35000)},
 'plasma':{'cruiser':(1200,40,.3,1500,1,10,12000),'capital':(3500,60,.2,1500,.8,4,20000)},
 'radiation':{'cruiser':(300,0,.5,3000,1,10,8000),'capital':(800,0,.4,3000,1,4,12000)},
 # Missiles: warhead HP, -, missiles/s per launcher, launch kick m/s, -, -, engage range m.
 'missile':{'frigate':(800,0,.2,100,0,0,15000),'cruiser':(3000,0,.1,100,0,0,25000),'capital':(5000,0,.05,100,0,0,20000)},
 # Mass driver: a slug of rock, slow enough to see coming and sidestep.
 'mass_driver':{'cruiser':(6000,300,.05,600,1,6,15000),'capital':(20000,500,.03,500,1,3,20000)},
 # EM defence: HP to each missile, -, pulses/s, -, -, -, pulse radius m.
 'em':{'cruiser':(100,0,.2,1,0,0,1500),'capital':(100,0,.25,1,0,0,2500)},
}
AMMO={'cannon':1,'point_defence':.1,'railgun':5,'laser':1,'plasma':3,'radiation':2,'missile':1,'em':5,'mass_driver':20}
EXTRA={'laser':{'corvette':{'lock_s':1.5},'frigate':{'lock_s':2},'cruiser':{'lock_s':3},'capital':{'lock_s':4}},
       'plasma':{'cruiser':{'splash':400},'capital':{'splash':800}},
       'railgun':{'cruiser':{'charge_s':3},'capital':{'charge_s':5}},
       # blast radius m, thrust m/s2, fuel s, missile HP
       'missile':{c:dict(splash=b,missile_accel=a,burn_s=f,missile_hp=h) for c,(b,a,f,h) in
                  {'frigate':(60,150,30,20),'cruiser':(120,120,40,40),'capital':(250,100,50,60)}.items()}}
# Economy modules. Holds: tonnes of gas and metal together. Depots: tonnes of each, transfer t/s,
# docking range m. Scoops and rigs: t/s and reach m.
HOLD={'drone':2000,'harvester':4000,'transport':20000,'tender':3000}
DEPOT={'cruiser':(50000,200,1500),'capital':(200000,500,3000)}
TOOL={'scoop':(40,600),'miner':(30,600)}
SUPPORT_SENSOR={'drone':5000,'harvester':15000,'transport':15000,'tender':15000}
SUPPORT_UPLINK={'harvester':160000,'transport':160000,'tender':160000}
# Active and special sensors (docs/sensors.md), range m. Not every hull carries every band: small
# and support craft are passive only; a corvette is a radar picket; a frigate paints with lidar
# (lasers also paint at their own range); a cruiser adds a jammer; a capital ship feels grav.
# Radar and grav ranges are for a frigate-sized hull (radar) or a frigate at full burn (grav).
ACTIVE={'corvette':{'radar':80000},'frigate':{'lidar':15000},'cruiser':{'radar':150000,'lidar':30000,'jammer':15000},
        'capital':{'radar':250000,'lidar':45000,'grav':300000}}
# Repair bays (docs/wrecks.md): structure or module HP a second, reach m. The mothership's is a yard.
REPAIR={'tender':(40,800),'cruiser':(120,1500),'capital':(400,3000)}
# Crew complement (docs/wrecks.md). Drones are unmanned.
CREW={'fighter':1,'corvette':12,'frigate':60,'cruiser':400,'capital':2500,'drone':0,'harvester':20,'transport':30,'tender':80}
# Crew reserve: spare crew carried for recrewing (berths), and new crew trained a minute.
BERTHS={'tender':(300,0),'cruiser':(600,6),'capital':(3000,30)}
def layout(cid):
    M=[]
    def m(t,name,half,at,mirror=False,**kw): M.append(dict(type=t,name=name,half=half,at=at,mirror=mirror,**kw))
    if cid in SUPPORT:
        m('reactor','Reactor',(.06,.05,.07),(0,0,-.3))
        m('engine','Engine',(.05,.06,.045),(.08,0,-.44),True)
        m('thruster','Bow thrusters',(.025,.04,.04),(.09,0,.33),True)
        m('thruster','Aft thrusters',(.025,.025,.04),(.17,0,-.16),True)
        m('sensor','Sensor mast',(.03,.04,.05),(0,.13,.08))
        if cid in SUPPORT_UPLINK: m('uplink','Uplink',(.025,.03,.025),(0,.13,-.005))
        m('hold','Hold',(.1,.07,.16),(0,0,-.03))
        if cid=='tender':
            m('repair','Repair bay',(.06,.05,.06),(0,0,.33))
        if cid=='harvester':
            m('scoop','Gas scoop',(.08,.06,.05),(0,0,.33))
            m('miner','Mining rig',(.04,.025,.06),(0,-.1,.2))
        return M
    big = cid in ('cruiser','capital')
    if cid=='capital':
        m('reactor','Reactor',(.05,.05,.06),(0,0,-.04))
        m('reactor','Reactor',(.04,.05,.06),(.07,0,-.2),True)
    elif cid=='cruiser':
        m('reactor','Reactor',(.04,.05,.07),(.06,0,-.12),True)
    else:
        m('reactor','Reactor',(.06,.05,.07),(0,0,-.12))
    if cid=='fighter':
        m('engine','Engine',(.08,.06,.045),(0,0,-.44))
    elif cid=='capital':
        m('engine','Engine inner',(.035,.06,.045),(.045,0,-.44),True)
        m('engine','Engine outer',(.035,.06,.045),(.11,0,-.44),True)
    else:
        m('engine','Engine',(.05,.06,.045),(.08,0,-.44),True)
    m('thruster','Bow thrusters',(.025,.04,.04),(.09,0,.33),True)
    m('thruster','Aft thrusters',(.025,.025,.04),(.17,0,-.16),True)
    if big: m('thruster','Mid thrusters',(.025,.025,.04),(.17,0,.16),True)
    m('sensor','Sensor mast',(.03,.04,.05),(0,.13,.08),range=0)
    if cid!='fighter':
        m('uplink','Command uplink' if cid=='capital' else 'Uplink',(.025,.03,.025),(0,.13,-.005))
    if big: m('sensor','Bow array',(.04,.04,.025),(0,0,.37),range=0)
    act=ACTIVE.get(cid,{})
    if 'radar' in act: m('sensor','Radar',(.03,.03,.03),(0,.15,.2),band='radar')
    if 'lidar' in act: m('sensor','Lidar',(.015,.015,.02),(0,.05,.36) if big else (0,-.05,.36),band='lidar')
    if 'grav' in act: m('sensor','Grav sensor',(.03,.03,.03),(0,.06,-.12),band='grav')
    if 'jammer' in act: m('jammer','Jammer',(.025,.02,.03),(0,.1,-.12))
    if cid in DEPOT: m('depot','Depot',(.05,.04,.07),(0,0,.17))
    # Defences (docs/weapons.md): every combat hull is crewed; corvettes and up carry shields.
    m('life_support','Life support',(.03,.03,.03),(0,0,.03))
    if cid in SHIELD: m('shield','Shield generator',(.03,.04,.03),(0,0,-.31))
    if cid in REPAIR: m('repair','Repair yard' if cid=='capital' else 'Repair bay',(.03,.03,.04),(0,-.06,.05))
    if cid=='fighter':
        m('gun','Cannon',(.02,.02,.06),(.17,0,.12),True,kind='cannon')
    else:
        m('gun','Dorsal turret',(.03,.012,.04),(0,.092,.25),kind={'corvette':'laser','frigate':'cannon'}.get(cid,'railgun'))
        m('gun','Wing gun',(.02,.02,.05),(.17,0,.12),True,kind='cannon')
        if cid=='corvette':
            m('gun','Point defence',(.02,.01,.02),(0,-.092,.15),kind='point_defence')
        else:
            m('gun','Ventral turret',(.03,.012,.04),(0,-.092,.15),kind='cannon')
            m('gun','Point defence',(.02,.01,.02),(0,-.07,-.3),kind='point_defence')
        if cid=='frigate':
            m('gun','Bow laser',(.02,.02,.03),(0,.05,.36),kind='laser')
            m('gun','Missile launcher',(.02,.01,.03),(0,.07,-.05),kind='missile')
        if big:
            m('gun','Missile launcher',(.02,.01,.03),(.07,.07,-.05),True,kind='missile')
            m('gun','EM projector',(.02,.02,.02),(0,-.07,.3),kind='em')
            if cid=='cruiser': m('gun','Mass driver',(.03,.015,.06),(0,-.085,.0),kind='mass_driver')
        if big:
            m('gun','Aft turret',(.03,.012,.04),(0,.092,-.2),kind='laser')
            m('gun','Broadside',(.012,.03,.04),(.13,0,0),True,kind='plasma')
            m('gun','Radiation projector',(.025,.025,.03),(0,-.05,.37),kind='radiation')
        if cid=='capital':
            m('gun','Dorsal point defence',(.02,.01,.02),(.08,.092,.1),True,kind='point_defence')
            m('gun','Ventral aft turret',(.03,.012,.04),(0,-.092,-.25),kind='cannon')
    return M
def boxinertia(parts):
    mass=sum(p[0] for p in parts); com=[sum(p[0]*p[2][k] for p in parts)/mass for k in range(3)]
    I=[0,0,0]
    for m,h,c in parts:
        r=[c[k]-com[k] for k in range(3)]
        I[0]+=m/3*(h[1]**2+h[2]**2)+m*(r[1]**2+r[2]**2)
        I[1]+=m/3*(h[0]**2+h[2]**2)+m*(r[0]**2+r[2]**2)
        I[2]+=m/3*(h[0]**2+h[1]**2)+m*(r[0]**2+r[1]**2)
    return mass,com,I
r=lambda v:[round(x,3) for x in v]
for cid,name,L,cruise,acc,turn,shp,dens,shield,arm,mhp in C:
    parts=[]
    for h,c in HULL:
        h=[x*L for x in h]; c=[x*L for x in c]
        parts.append((8*h[0]*h[1]*h[2]*dens,h,c))
    mods=layout(cid)
    expanded=[]
    for mo in mods:
        h=[x*L for x in mo['half']]; c=[x*L for x in mo['at']]
        mo['half']=r(h); mo['at']=r(c)
        mo['mass_t']=round(8*h[0]*h[1]*h[2]*DENS[mo['type']]/1000,3)
        for k in ([1,-1] if mo['mirror'] else [1]):
            cc=[c[0]*k,c[1],c[2]]
            parts.append((mo['mass_t']*1000,h,cc)); expanded.append((mo,cc))
    mass,com,I=boxinertia(parts)
    n=lambda t:sum(1 for mo,_ in expanded if mo['type']==t)
    thrust=acc*mass/n('engine')/1000
    lever=sum(math.dist(cc,com) for mo,cc in expanded if mo['type']=='thruster')
    tthr=turn*max(I)/lever/1000
    Ptot=mass*150  # W
    draw={'jammer':.05,'engine':.5,'thruster':.1,'sensor':.15,'gun':.25,'uplink':.02,'scoop':.1,'miner':.1,'hold':0,'depot':0,'repair':.05,'shield':.06,'life_support':.01}
    nreact=n('reactor'); share={1:1.1,2:.62,3:.42}[nreact]
    # Sensor range: how far it sees a 250 m frigate by eye. Uplink: relay range (see docs/uplink.md).
    sens_range={'fighter':10000,'corvette':20000,'frigate':40000,'cruiser':70000,'capital':120000}.get(cid) or SUPPORT_SENSOR[cid]
    gun_range={'fighter':3000,'corvette':5000,'frigate':10000,'cruiser':20000,'capital':35000}.get(cid,0)
    uplink_range={'corvette':160000,'frigate':320000,'cruiser':600000,'capital':1200000}.get(cid,0)
    uplink_range=SUPPORT_UPLINK.get(cid,uplink_range)
    out=[]
    for mo in mods:
        t=mo['type']; d=dict(type=t,name=mo['name'],half=mo['half'],at=mo['at'],mass_t=mo['mass_t'])
        if mo['mirror']: d['mirror']=True
        hpm={'reactor':1.2,'engine':1.0,'thruster':.5,'sensor':.6,'gun':.7,'uplink':.5,'hold':.8,'scoop':.5,'miner':.6,'depot':1.0,'repair':.6,'shield':.8,'life_support':.5,'jammer':.5}[t]
        d['hp']=round(mhp*hpm)
        d['armour']=round(arm[4]*{'reactor':.4,'engine':.2,'thruster':.1,'sensor':.1,'gun':.3,'uplink':.1,'hold':.2,'scoop':.1,'miner':.2,'depot':.4,'repair':.2,'shield':.3,'life_support':.3,'jammer':.1}[t])
        if t=='reactor': d['power_mw']=round(Ptot*share/1e6,3)
        elif draw[t]>0: d['power_mw']=round(Ptot*draw[t]/n(t)/1e6,4)
        if t=='hold': d['capacity_t']=HOLD[cid]
        if t=='depot': d['capacity_t'],d['rate_t'],d['range']=DEPOT[cid]
        if t in TOOL: d['rate_t'],d['range']=TOOL[t]
        if t=='repair': d['rate_t'],d['range']=REPAIR[cid]
        if t=='engine': d['thrust_kn']=round(thrust,1)
        if t=='thruster': d['thrust_kn']=round(tthr,2)
        if t=='sensor' and 'band' in mo:
            d['band']=mo['band']; d['range']=ACTIVE[cid][mo['band']]
        elif t=='sensor': d['range']=sens_range if mo['name']=='Sensor mast' else round(sens_range*.6)
        if t=='jammer': d['range']=ACTIVE[cid]['jammer']
        if t=='uplink':
            d['range']=uplink_range
            if cid=='capital': d['command']=True
        if t=='gun':
            k=mo['kind']; g=WEAPON[k][cid]
            d.update(kind=k,range=g[6],damage=g[0],penetration=g[1],rate=g[2],muzzle_velocity=g[3],spread_mrad=g[4])
            if g[5]: d['traverse_dps']=g[5]
            if mo['name'] in ARC: d['facing'],d['arc_deg']=list(ARC[mo['name']][0]),ARC[mo['name']][1]
            if AMMO[k]!=1: d['ammo']=AMMO[k]
            d.update(EXTRA.get(k,{}).get(cid,{}))
        if t=='shield': d['shield'],d['regen']=SHIELD[cid]
        out.append(d)
    doc=dict(name=name,role=cid,length=L,cruise_speed=cruise,structure_hp=shp*2,structure_density=dens,internal_shielding=shield,crew=CREW[cid],**({'berths':BERTHS[cid][0],'training':BERTHS[cid][1]} if cid in BERTHS else {}),
        armour=dict(bow=arm[0],stern=arm[1],dorsal=arm[2],ventral=arm[3],port=arm[4],starboard=arm[4]),
        hull=[dict(half=r([x*L for x in h]),at=r([x*L for x in c])) for h,c in HULL],modules=out)
    if cid in ARSENAL: doc['arsenal']=dict(zip(('energy','kinetic','missile'),ARSENAL[cid]))
    s=json.dumps(doc,indent=1)
    # compact the small arrays and module objects onto one line each
    s=re.sub(r'\[\s+([^\[\]{}]*?)\s+\]',lambda m:'['+re.sub(r'\s+',' ',m.group(1))+']',s)
    s=re.sub(r'\{\s+("half"[^{}]*?)\s+\}',lambda m:'{'+re.sub(r'\n\s*',' ',m.group(1))+'}',s)
    s=re.sub(r'\{\s+("type"[^{}]*?)\s+\}',lambda m:'{'+re.sub(r'\n\s*',' ',m.group(1))+'}',s)
    open(OUT+cid+'.json','w').write(s+'\n')
    print(cid, 'mass %.0f t'%(mass/1000), 'modules',len(expanded), 'thrust/eng kN',round(thrust), 'thr kN',round(tthr,2))
