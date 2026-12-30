% Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
% All rights reserved.
%
% Redistribution and use in source and binary forms, with or without
% modification, are permitted under the terms of the BSD 3-Clause License.
% See the LICENSE file in the project root for full license text.

function UpdateTime(time, fromC)
global D3dUICtrlHandles

if (~isempty(D3dUICtrlHandles))
    
    [imageData, ~, ~] = D3d.UI.Ctrl.GetUserData();
    if(time < 1)
        time = 1;
    elseif(time > imageData.NumberOfFrames)
        time = imageData.NumberOfFrames;
    end
    
    set(D3dUICtrlHandles.handles.tb_curFrame,'String',num2str(time));
    set(D3dUICtrlHandles.handles.s_curFrame,'Value', time);
    
    if (~exist('fromC','var') || isempty(fromC) || fromC~=1)
        D3d.Viewer.SetFrame(time);
    end
end
end
