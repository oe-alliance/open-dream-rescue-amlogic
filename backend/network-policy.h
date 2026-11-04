/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_NETWORK_POLICY_H
#define ODR_NETWORK_POLICY_H
#include <stdbool.h>
#include <linux/ethtool.h>
#include <string.h>
static inline unsigned int odr_network_speeds(void)
{
	return ADVERTISED_10baseT_Half|ADVERTISED_10baseT_Full|ADVERTISED_100baseT_Half|ADVERTISED_100baseT_Full|ADVERTISED_1000baseT_Half|ADVERTISED_1000baseT_Full;
}
static inline unsigned int odr_network_advertise(const char *mode,unsigned int supported,unsigned int previous)
{
	unsigned int wanted=!strcmp(mode,"100")?ADVERTISED_100baseT_Full:!strcmp(mode,"1000")?ADVERTISED_1000baseT_Full:!strcmp(mode,"auto")?supported&odr_network_speeds():0;
	if(!wanted || (wanted&supported)!=wanted || !(supported&SUPPORTED_Autoneg))return 0;
	return (previous&~odr_network_speeds())|wanted|ADVERTISED_Autoneg;
}
static inline bool odr_network_fallback_due(const char *mode,bool lease,bool attempted,long age)
{
	return !strcmp(mode,"auto") && !lease && !attempted && age>=60;
}
#endif
