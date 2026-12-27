"""The first training battle begins before there is a home screen, also when a save from an earlier start is there."""
from pathlib import Path
import shutil,subprocess,tempfile,unittest

ROOT=Path(__file__).resolve().parents[2]


@unittest.skipUnless(shutil.which('clang'),'C compiler unavailable')
class GuestFirstBattleTests(unittest.TestCase):
    def test_nothing_is_read_from_a_home_screen_that_is_not_there(self):
        # A player who left the first battle has a save without a win. The original client then goes from its loading
        # screen straight to that battle (14104), and its getter for the home screen answers NULL.
        save=(ROOT/'tools/clash_guest/save.inc').read_text()
        begin=save.index('static void capture_current_home(');end=save.index('void guest_snapshot(')
        with tempfile.TemporaryDirectory() as temporary:
            directory=Path(temporary);source=directory/'first.c';exe=directory/'first'
            source.write_text(r'''
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
typedef uintptr_t u32;typedef unsigned char u8;
static int save_initialized=1,battle_started,committed_wins,requested_kind,reward_applied,captured;
static u32 pending_size,pending_kind,pending_id,completed_kind,completed_id;
static u8 screen[1024],mode[1024],house[1024],player[1024];
static void *home_clock_logic=mode,*delivered_home=house;
#define FIELD(p,offset) (*(u32 *)((u8 *)(p)+(offset)*2))
#define BYTE(p,offset) (*((u8 *)(p)+(offset)*2))
static void *native(void) {fprintf(stderr,"unexpected native call\n");exit(2);}
#define CALL(address,result,args) ((result (*)args)native)
static int clan_capture_ready(void *avatar) {return 1;}
static void account_home_clock(void *logic,void *home,int stamp) {}
static void prepare_reward(void *home,void *avatar) {}
static void shop_refresh(void *logic,void *home,u32 now) {}
static u32 wall_epoch(void) {return 0;}
static void capture_native(void *home,void *avatar) {++captured;}
'''+save[begin:end]+r'''
int main(int argc,char **argv) {
    if(argc>1)capture_current_home(0,1);
    else {
        FIELD(screen,0x54)=(u32)mode;FIELD(mode,0x30)=(u32)house;FIELD(mode,0x34)=(u32)player;
        capture_current_home(screen,1);
    }
    return captured;
}
''')
            result=subprocess.run(['clang','-std=c11','-O0','-I'+str(ROOT/'tools/clash_guest'),str(source),'-o',str(exe)],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            self.assertEqual(subprocess.run([str(exe)]).returncode,1,'a home screen that is there is saved')
            self.assertEqual(subprocess.run([str(exe),'none']).returncode,0,'the battle begins, and there is nothing to save')


if __name__=='__main__':unittest.main()
