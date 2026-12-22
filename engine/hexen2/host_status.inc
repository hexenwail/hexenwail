/* Status and ping for both Hexen II hosts. The caller handles console
 * forwarding and selects the output destination and version precision. */
static void Host_PrintStatus (void (*print_fn) (unsigned int, const char *, ...)
						FUNCP_PRINTF(2,3), int precision)
{
	int i;

	print_fn (_PRINT_NORMAL, "host:    %s\n", Cvar_VariableString ("hostname"));
	print_fn (_PRINT_NORMAL, "version: %4.*f\n", precision, ENGINE_VERSION);
	if (tcpipAvailable)
		print_fn (_PRINT_NORMAL, "tcp/ip:  %s\n", my_tcpip_address);
	print_fn (_PRINT_NORMAL, "map:     %s\n", sv.name);
	print_fn (_PRINT_NORMAL, "players: %i active (%i max)\n\n",
			net_activeconnections, svs.maxclients);
	for (i = 0; i < svs.maxclients; i++)
	{
		client_t *client = &svs.clients[i];
		int seconds;

		if (!client->active)
			continue;
		seconds = (int)(net_time - NET_QSocketGetTime (client->netconnection));
		print_fn (_PRINT_NORMAL, "#%-2u %-16.16s  %3i  %2i:%02i:%02i\n",
				(unsigned)i + 1, client->name, (int)client->edict->v.frags,
				seconds / 3600, seconds / 60 % 60, seconds % 60);
		print_fn (_PRINT_NORMAL, "   %s\n", NET_QSocketGetAddressString (client->netconnection));
	}
}

static void Host_PrintPings (void)
{
	int i, j;

	SV_ClientPrintf (0, "Client ping times:\n");
	for (i = 0; i < svs.maxclients; i++)
	{
		client_t *client = &svs.clients[i];
		float total = 0;

		if (!client->active)
			continue;
		for (j = 0; j < NUM_PING_TIMES; j++)
			total += client->ping_times[j];
		total /= NUM_PING_TIMES;
		SV_ClientPrintf (0, "%4i %s\n", (int)(total * 1000), client->name);
	}
}
