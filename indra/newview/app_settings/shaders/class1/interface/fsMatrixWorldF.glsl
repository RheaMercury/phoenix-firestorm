// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
// One local stage, in screen coordinates for travel and world metres for echoes.
in vec2 stage_uv;
out vec4 frag_color;
uniform vec4 stage; // seconds, tunnel/loading/departure, normalized ghost age, opacity
uniform vec4 walk;  // aspect or billboard half extent, lateral offset, distance, gait
uniform vec2 pose[15];
uniform int style_id;

float hashCell(vec2 p)
{
    vec3 q = fract(p.xyx * vec3(.1031, .1030, .0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

void palette(out vec3 dark, out vec3 glow, out vec3 peak)
{
    dark = vec3(.003,.026,.021);
    glow = vec3(.03,.95,.44);
    peak = vec3(.72,1.,.83);
    if (style_id == 1) { dark=vec3(.05,.026,.14); glow=vec3(.57,.43,1.); peak=vec3(1.,.81,.99); }
    if (style_id == 2) { dark=vec3(.78,.85,.9); glow=vec3(.08,.52,.68); peak=vec3(1.); }
    if (style_id == 3) { dark=vec3(.16,.071,.032); glow=vec3(1.,.65,.18); peak=vec3(1.,.99,.81); }
    if (style_id == 4) { dark=vec3(.06,.007,.016); glow=vec3(1.,.17,.012); peak=vec3(1.,.85,.22); }
    if (style_id == 5) { dark=vec3(.004,.048,.13); glow=vec3(.045,.89,.91); peak=vec3(.74,1.,.84); }
    if (style_id == 6) { dark=vec3(.057,.009,.12); glow=vec3(1.,.069,.5); peak=vec3(.21,.97,1.); }
}

float segment(vec2 p, vec2 a, vec2 b, float ra, float rb)
{
    vec2 v = b-a;
    float h = clamp(dot(p-a,v)/max(dot(v,v),.00001),0.,1.);
    return length(p-a-v*h)-mix(ra,rb,h);
}

// The same tapered limbs follow the last visible rig or a walking stand-in.
float figure(vec2 p, bool rig, float stride)
{
    vec2 pelvis = rig ? pose[0] : vec2(0.);
    vec2 chest = rig ? pose[1] : vec2(0.,.433);
    vec2 head = rig ? pose[2] : vec2(0.,.716);
    float d = segment(p, pelvis, chest, .134, .166);
    d = min(d, segment(p, chest, head, .071, .064));
    d = min(d, length((p-head)*vec2(1.,.81))-.117);
    for (int i=0; i<2; ++i)
    {
        int j = 3+i*3;
        float s = float(i)*2.-1.;
        float stepPhase = stride*s;
        vec2 shoulder = rig ? pose[j] : vec2(s*.175,.461);
        vec2 elbow = rig ? pose[j+1] : vec2(s*(.229+.029*stepPhase),.19+.05*stepPhase);
        vec2 hand = rig ? pose[j+2] : vec2(s*(.249+.045*stepPhase),-.058+.095*stepPhase);
        vec2 hip = rig ? pose[j+6] : vec2(s*.087,-.024);
        vec2 knee = rig ? pose[j+7] : vec2(s*.104,-.444-.086*stepPhase);
        vec2 foot = rig ? pose[j+8] : vec2(s*(.115+.031*stepPhase),-.88-.131*stepPhase);
        d = min(d, segment(p,chest,shoulder,.119,.082));
        d = min(d, segment(p,shoulder,elbow,.08,.054));
        d = min(d, segment(p,elbow,hand,.06,.042));
        d = min(d, segment(p,pelvis,hip,.129,.101));
        d = min(d, segment(p,hip,knee,.103,.066));
        d = min(d, segment(p,knee,foot,.074,.044));
        d = min(d, length((p-foot)*vec2(1.,.7))-.057);
    }
    return d;
}

float rain(vec2 uv)
{
    vec2 cell = uv*vec2(32.,20.);
    float column = hashCell(vec2(floor(cell.x),5.));
    cell.y += stage.x*(2.+column*5.);
    vec2 bit = floor(fract(cell)*vec2(4.,6.));
    float lit = step(.48,hashCell(floor(cell)*11.+bit))*step(bit.x,2.)*step(bit.y,4.);
    return lit*exp2(-5.*fract(cell.y*.082+column));
}

#ifdef FS_MATRIX_SHELL
uniform vec4 shell_axis;
in vec3 shell_pos;
in float ember;

void main()
{
    vec3 dark, glow, peak;
    palette(dark,glow,peak);
    float t = stage.x;
    float age = stage.z;
    if (stage.y > 2.5)
    {
        float fade = smoothstep(.20,.5,age)*(1.-smoothstep(.61,1.,age));
        if (ember > .43*fade) discard;
        frag_color = vec4(mix(glow,peak,ember*2.),fade);
        return;
    }

    vec3 n = cross(dFdx(shell_pos),dFdy(shell_pos));
    n *= inversesqrt(max(dot(n,n),1e-24));
    vec3 front = vec3(-shell_axis.y,shell_axis.x,0.);
    float rim = 1.-min(1.,abs(dot(n,front)));
    float y = shell_pos.z;
    float scan = exp2(-17.*abs(fract(y*.52-t*.37)-.5));
    float grain = .5+.5*sin(y*105.-t*5.);
    if (style_id==0) grain = rain(stage_uv*1.8);
    if (style_id==4) grain = .5+.5*sin(y*22.-t*8.+sin(stage_uv.x*24.+t)*3.);
    if (style_id==1 || style_id==5) grain = .5+.5*sin(13.*y+sin(stage_uv.x*13.+t)*2.-2.*t);
    vec3 body = vec3(.013,.018,.035)+glow*(.16+.25*grain+.22*abs(n.z));
    body += peak*(.49*rim*rim+.46*scan);

    // A common pixel mask across overlapping layers prevents dense hair and
    // clothing from accumulating to an opaque mass during the fade.
    float mask = hashCell(floor(gl_FragCoord.xy));
    float coverage = stage.y < .5 ? stage.w : .77;
    if (stage.y>1.5)
    {
        float breakup = hashCell(floor(stage_uv*44.));
        coverage *= 1.-smoothstep(.16+.26*breakup,.52+.28*breakup,age);
        body = mix(body,peak,.32);
    }
    if (mask >= coverage) discard;
    frag_color = vec4(body,1.);
}
#else
uniform vec3 shadow_at; // where the feet are on the screen, and how strong their shadow is

float lines(vec2 v)
{
    vec2 w = max(fwidth(v),vec2(.0001));
    vec2 ink = (1.-smoothstep(vec2(0.),w*1.25,abs(fract(v+.5)-.5)))*(1.-smoothstep(.12,.5,w));
    return max(ink.x,ink.y);
}

vec3 corridor(vec2 uv, vec3 dark, vec3 glow, vec3 peak)
{
    float t = stage.x;
    vec2 q = uv-vec2(-walk.y*.19,.125);
    float r = length(q);
    float wall = max(abs(q.y),abs(q.x)*.64);
    float depth = 1./max(.036,wall);
    float travel = walk.z + t*.42;
    float z = depth + travel;
    vec2 surface = vec2((abs(q.y) > abs(q.x)*.64 ? q.x : q.y)*depth,z);
    float grid = lines(surface*vec2(3.,1.));
    float rail = exp2(-78.*abs(abs(q.x)-abs(q.y)*1.55));
    float mist = exp2(-2.8*r);
    float portal = exp2(-40.*abs(r-.123));
    float angle = atan(q.y,q.x+.000001);
    float stars = hashCell(floor(vec2(angle*47.,z*1.25)));
    float spark = smoothstep(.975,1.,stars)*smoothstep(.11,.33,r);
    spark *= .26 + .74*smoothstep(.68,.96,fract(z*1.25));
    float veil = sin(5.*angle + t + 2.*sin(q.x*6.-t) + r*9.);
    float light = .08 + .36*mist + rail*.72 + grid*.26*smoothstep(.09,.47,r);
    if (style_id == 0)
        light += rain(vec2(q.x,q.y)+vec2(.021*travel,0.))*.78;
    if (style_id == 1)
        light = .28*light + .36*mist + (.23+.17*veil)*exp2(-3.*abs(q.y-.19*sin(q.x*5.+t)));
    if (style_id == 5)
    {
        float arc = q.y-.25*sin(q.x*3.+t*.62)-.12*sin(q.x*7.-t*.37);
        float curtain = .5+.5*sin(q.x*93.+t+sin(q.x*14.-t)*4.);
        light = .43*light + (.58+.23*curtain)*exp2(-6.*abs(arc)) + .26*mist;
        peak = mix(peak,vec3(.45,.46,1.),smoothstep(.08,.52,arc));
    }
    if (style_id == 2)
        light = .18*light + .06*grid + .12*step(.86,fract(surface.x*3.));
    if (style_id == 3)
        light += .19*(1.+sin(32.*angle+t))*mist + .39*exp2(-80.*abs(r-.18));
    if (style_id == 4)
    {
        float fire = .23*sin(q.x*24.+sin(q.y*7.-t*4.))+.13*sin(q.x*51.+q.y*12.-t*5.);
        light += .65*smoothstep(.35,1.1,abs(q.x)-q.y*.48+fire);
    }
    if (style_id == 6)
        light += .32*lines(vec2(r*6.+travel*.3,angle*2.)) + .18*step(.5,fract(q.y*22.))*mist;
    vec3 col = dark + glow*light + peak*(portal*.64+mist*mist*.81+spark*.47);
    return col*(1.-.31*smoothstep(.48,1.6,r));
}

void main()
{
    vec3 dark, glow, peak;
    palette(dark,glow,peak);
    float t = stage.x;
    if (stage.y < .5)
    {
        vec2 uv = stage_uv*vec2(walk.x,1.);
        vec3 col = corridor(uv,dark,glow,peak);
        float stride = sin(walk.w);
        vec2 shadow = (uv-shadow_at.xy)*vec2(4.3,23.);
        col *= 1.-.54*shadow_at.z*exp2(-dot(shadow,shadow));
        vec2 p = (uv-vec2(walk.y,-.288+.014*stride*stride))/.49;
        float aa = max(fwidth(p.y),.003);
        if (stage.z < .5 && abs(p.x)<.62 && abs(p.y)<1.3)
        {
            float d = figure(p,false,stride);
            float rim = exp2(-55.*abs(d));
            float band = .5+.5*sin(p.y*126.-6.*t);
            vec3 body = vec3(.014,.023,.046)+glow*(.09+.13*band+.25*exp2(-13.*abs(d)));
            if (style_id==0) body += glow*rain(p);
            col = mix(col,body,1.-smoothstep(-aa,aa,d))+peak*rim*.83;
        }
        frag_color = vec4(col,stage.w);
        return;
    }

    vec2 p = stage_uv*walk.x;
    float aa = max(fwidth(p.y),.004);
    float age = stage.z;
    float scatter = smoothstep(.19,.94,age);
    float size = max(.028,aa);
    vec2 cell = floor((p-vec2(0.,.46*scatter))/size);
    float seed = hashCell(cell);
    vec2 drift = vec2(hashCell(cell+9.)-.5,hashCell(cell-5.)-.26);
    vec2 samplePos = p-scatter*(drift*1.28+vec2(0.,.28));
    bool rig = length(pose[2]-pose[0])>.17;
    float d = figure(samplePos,rig,0.);
    if (style_id == 4)
        peak = mix(peak,vec3(1.,.23,.02),smoothstep(-.4,.7,p.y));
    float fill = 1.-smoothstep(-aa,aa,d);
    float rim = exp2(-42.*abs(d));
    float pulse = exp2(-12.*abs(fract(p.y*.55-t*.47)-.5));
    float grain = style_id==0 ? rain(p) : .5+.5*sin(p.y*72.-t*5.);
    if (style_id == 4)
        grain = .5+.5*sin(p.y*21.-t*8.+3.*sin(p.x*38.+t*3.));
    if (style_id == 1 || style_id == 5)
        grain = .5+.5*sin(p.y*12.+3.*sin(p.x*11.+t)-2.*t);
    float opacity = fill*(.46+.25*grain+.27*pulse)+rim*.48;
    vec3 col = mix(glow,peak,clamp(rim+pulse+.29*grain,0.,1.));
    if (stage.y>1.5)
    {
        opacity *= (1.-smoothstep(.53,1.,age))*smoothstep(scatter*.63,scatter*.63+.09,seed+.1);
        col = mix(col,peak,scatter*seed);
    }
    frag_color = vec4(col,min(1.,opacity));
}
#endif
