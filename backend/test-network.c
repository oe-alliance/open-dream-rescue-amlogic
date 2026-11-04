/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include "network-policy.h"
int main(void)
{
	unsigned int supported=odr_network_speeds()|SUPPORTED_Autoneg|SUPPORTED_TP;
	unsigned int previous=supported|ADVERTISED_Pause;
	unsigned int hundred=odr_network_advertise("100",supported,previous);
	assert((hundred&odr_network_speeds())==ADVERTISED_100baseT_Full);
	assert(hundred&ADVERTISED_Autoneg);assert(hundred&ADVERTISED_Pause);
	assert((odr_network_advertise("1000",supported,previous)&odr_network_speeds())==ADVERTISED_1000baseT_Full);
	assert(odr_network_advertise("auto",supported,hundred)==previous);
	assert(!odr_network_advertise("1000",supported&~SUPPORTED_1000baseT_Full,previous));
	assert(!odr_network_advertise("100",supported&~SUPPORTED_Autoneg,previous));
	assert(!odr_network_advertise("bad",supported,previous));
	assert(!odr_network_fallback_due("auto",false,false,59));
	assert(odr_network_fallback_due("auto",false,false,60));
	assert(!odr_network_fallback_due("auto",true,false,120));
	assert(!odr_network_fallback_due("auto",false,true,120));
	assert(!odr_network_fallback_due("1000",false,false,120));
	assert(!odr_network_fallback_due("100",false,false,120));
	puts("PASS network: speed advertisements, autonegotiation, unsupported modes, DHCP deadline, one attempt, manual override");
	return 0;
}
