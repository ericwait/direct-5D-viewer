% Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
% All rights reserved.
%
% Redistribution and use in source and binary forms, with or without
% modification, are permitted under the terms of the BSD 3-Clause License.
% See the LICENSE file in the project root for full license text.

function Check(src, evnt)
global D3dUICtrlHandles EXT_MESAGE_FUNC

msgs = D3d.Viewer.Poll();

if (strcmp(msgs(1).command,'null'))
    return
end

for i=1:length(msgs)
    %% inform the master program of the events 
    % Send these first otherwise if D3d closes, none of the other messages
    % gets handled.
    if (~isempty(EXT_MESAGE_FUNC))
        %% pass the message on
        try
            EXT_MESAGE_FUNC(msgs(i));
        catch err
            warning(err.message)
        end
    else
        switch msgs(i).command
            case 'rightClick'
                if (msgs(i).val ~= -1)
                    fprintf('Right click value: %d\n',msgs(i).val);
                end
        end
    end
    
    %% run these commands reguardless of what any other function does
    try
        switch msgs(i).command
            case 'error'
                msg = sprintf('Error from C code: %s\n\tError Code:%f',msgs(i).message,msgs(i).val);
                %errordlg(msg,'','modal');
                warning(msg);
            case 'close'
                D3d.Close();
            case 'timeChange'
                D3d.UI.Ctrl.UpdateTime(msgs(i).val,true);
            case 'play'
                if (~isempty(D3dUICtrlHandles))
                    set(D3dUICtrlHandles.handles.cb_Play,'Value',msgs(i).val);
                end
            case 'rotate'
                if (~isempty(D3dUICtrlHandles))
                    set(D3dUICtrlHandles.handles.cb_Rotate,'Value',msgs(i).val);
                end
        end
    catch err
        warning(err.message)
    end
end
end
