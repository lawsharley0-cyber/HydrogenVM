.class Ltest/Purse; 1
.super Ljava/lang/Object;
.field coins:I 9
.field mine:Ltest/Purse; 9
.field shots:[I 9
.field lives:I 1
.field gold:J 1
.field twin:I 9
.field twin:J 9
.field tiny:B 9
.field small:S 9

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

.method more(IJB)V 9
.registers 4
sput v0, Ltest/Purse;->twin:I
sput-wide v1, Ltest/Purse;->twin:J
sput-byte v3, Ltest/Purse;->tiny:B
return-void
.end method

.method twinInt()I 9
.registers 1
sget v0, Ltest/Purse;->twin:I
return v0
.end method

.method twinLong()J 9
.registers 2
sget-wide v0, Ltest/Purse;->twin:J
return-wide v0
.end method

.method tiny()I 9
.registers 1
sget-byte v0, Ltest/Purse;->tiny:B
return v0
.end method

.method setSmall(S)V 9
.registers 1
sput-short v0, Ltest/Purse;->small:S
return-void
.end method

.method small()I 9
.registers 1
sget-short v0, Ltest/Purse;->small:S
return v0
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
