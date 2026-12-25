.class Ltest/PlayerSettings; 1
.super Ljava/lang/Object;

.method now()J 9
.registers 2
invoke-static Ljava/lang/System;->currentTimeMillis()J
move-result-wide v0
return-wide v0
.end method

.method language()Ljava/lang/String; 9
.registers 1
.outs 1
invoke-static Ljava/util/Locale;->getDefault()Ljava/util/Locale;
move-result-object v0
invoke-virtual Ljava/util/Locale;->toString()Ljava/lang/String;, v0
move-result-object v0
return-object v0
.end method

.method vibrate(Landroid/os/Vibrator;[JI)V 9
.registers 3
.outs 3
invoke-virtual Landroid/os/Vibrator;->vibrate([JI)V, v0, v1, v2
invoke-virtual Landroid/os/Vibrator;->cancel()V, v0
return-void
.end method
