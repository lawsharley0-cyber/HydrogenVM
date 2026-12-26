.class Ltest/Purse; 1
.super Ljava/lang/Object;
.field coins:I 9
.field mine:Ltest/Purse; 9
.field shots:[I 9
.field lives:I 1
.field gold:J 1

.method <init>()V 0x10001
.registers 1
.outs 1
invoke-direct Ljava/lang/Object;-><init>()V, v0
return-void
.end method

.method start()V 9
.registers 2
.outs 1
new-instance v0, Ltest/Purse;
invoke-direct Ltest/Purse;-><init>()V, v0
sput-object v0, Ltest/Purse;->mine:Ltest/Purse;
const/4 v1, 4
new-array v0, v1, [I
sput-object v0, Ltest/Purse;->shots:[I
return-void
.end method

.method set(IIJI)V 9
.registers 7
sput v2, Ltest/Purse;->coins:I
sget-object v0, Ltest/Purse;->mine:Ltest/Purse;
iput v3, v0, Ltest/Purse;->lives:I
iput-wide v4, v0, Ltest/Purse;->gold:J
sget-object v0, Ltest/Purse;->shots:[I
const/4 v1, 2
aput v6, v0, v1
return-void
.end method

.method coins()I 9
.registers 1
sget v0, Ltest/Purse;->coins:I
return v0
.end method

.method lives()I 9
.registers 1
sget-object v0, Ltest/Purse;->mine:Ltest/Purse;
iget v0, v0, Ltest/Purse;->lives:I
return v0
.end method

.method gold()J 9
.registers 2
sget-object v0, Ltest/Purse;->mine:Ltest/Purse;
iget-wide v0, v0, Ltest/Purse;->gold:J
return-wide v0
.end method

.method shots()I 9
.registers 2
sget-object v0, Ltest/Purse;->shots:[I
const/4 v1, 2
aget v0, v0, v1
return v0
.end method
