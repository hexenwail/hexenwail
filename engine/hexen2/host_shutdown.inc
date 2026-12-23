/* Both hosts have deactivated the server and detached any local client. */
static void Host_ShutdownClients (qboolean crash)
{
	int		i, count;
	sizebuf_t	buf;
	byte		message[4];
	double		start = Sys_DoubleTime();

	/* Flush pending reliable messages (including the final scores). */
	do
	{
		count = 0;
		for (i = 0, host_client = svs.clients; i < svs.maxclients; i++, host_client++)
		{
			if (!host_client->active || !host_client->message.cursize)
				continue;
			if (NET_CanSendMessage (host_client->netconnection))
			{
				NET_SendMessage (host_client->netconnection, &host_client->message);
				SZ_Clear (&host_client->message);
			}
			else
			{
				NET_GetMessage (host_client->netconnection);
				count++;
			}
		}
	}
	while (count && Sys_DoubleTime() - start <= 3.0);

	SZ_Init (&buf, message, sizeof(message));
	MSG_WriteByte (&buf, svc_disconnect);
	count = NET_SendToAll (&buf, 5.0);
	if (count)
		Con_Printf ("Host_ShutdownServer: NET_SendToAll failed for %d clients\n", count);

	for (i = 0, host_client = svs.clients; i < svs.maxclients; i++, host_client++)
	{
		if (host_client->active)
			SV_DropClient (crash);
	}

	/* Host_ClearMemory clears sv at the next spawn. */
	memset (svs.clients, 0, svs.maxclientslimit * sizeof(client_t));
}
